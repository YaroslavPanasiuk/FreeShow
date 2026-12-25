import { describe, expect, it, vi } from "vitest"
import { chooseEngine } from "./EngineProgram"

vi.mock("../../data/store", () => ({ config: { get: () => null } }))

const pc = { platform: "win32", forced: "", installed: "C:/FreeShow/engine/fsengine.exe", wanted: true, accelerated: true }

describe("which engine is used", () => {
    it("is the installed one when it is switched on", () => {
        expect(chooseEngine(pc)).toBe(pc.installed)
    })
    it("is none unless it is switched on", () => {
        expect(chooseEngine({ ...pc, wanted: false })).toBe("")
    })
    it("is none when it is not installed, or without hardware acceleration", () => {
        expect(chooseEngine({ ...pc, installed: "" })).toBe("")
        expect(chooseEngine({ ...pc, accelerated: false })).toBe("")
    })
    it("is the one given for tests, whatever the setting says", () => {
        expect(chooseEngine({ ...pc, forced: "D:/fsengine.exe", wanted: false, installed: "" })).toBe("D:/fsengine.exe")
    })
    it("is none on other systems", () => {
        expect(chooseEngine({ ...pc, platform: "linux", forced: "/fsengine" })).toBe("")
    })
})
