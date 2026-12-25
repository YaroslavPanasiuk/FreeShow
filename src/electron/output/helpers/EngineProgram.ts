import { existsSync } from "node:fs"
import path from "node:path"
import { config } from "../../data/store"

// Which program of the native output engine is used, if any. Windows only.

type Choice = { platform: string; forced: string; installed: string; wanted: boolean; accelerated: boolean }

/** forced: given for tests, used whatever the setting says; installed: empty when it is not there */
export function chooseEngine({ platform, forced, installed, wanted, accelerated }: Choice) {
    if (platform !== "win32") return ""
    // it takes the text from FreeShow's pages on the graphics card
    return forced || (wanted && accelerated ? installed : "")
}

const forced = process.env.FS_ENGINE || ""
let program: string | null = null

function installedEngine() {
    if (process.platform !== "win32" || !process.resourcesPath) return ""
    const file = path.join(process.resourcesPath, "engine", "fsengine.exe")
    return existsSync(file) ? file : ""
}

/** empty: no engine. Decided once, because the graphics card is chosen by it when FreeShow starts */
export function engineProgram() {
    program ??= chooseEngine({ platform: process.platform, forced, installed: installedEngine(), wanted: config.get("nativeEngine") === true, accelerated: config.get("disableHardwareAcceleration") !== true })
    return program
}

/** for the settings; available: there is something to switch on */
export function engineChoice() {
    return { available: !!installedEngine() || !!engineProgram(), on: config.get("nativeEngine") === true, forced: !!forced && !!engineProgram() }
}
