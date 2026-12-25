import { app } from "electron"
import { spawn } from "node:child_process"
import net from "node:net"
import { wait } from "../../utils/helpers"
import { type EngineEvents, EngineLink, type EngineOutput } from "./EngineLink"
import { type EnginePicture, pictureReader } from "./EnginePictures"
import type { VideoClock } from "./EngineVideos"

// The program of the native output engine: one for all outputs. It starts with the first of them and ends after the last.

export const ENGINE_PROGRAM = process.platform === "win32" ? process.env.FS_ENGINE || "" : ""
const PIPE = "freeshow-engine" // always the same, so a FreeShow that starts again finds a running engine
const ALONE_SECONDS = 120 // without FreeShow the pictures stay this long
const PAUSE_MS = 500
const VENDORS: { [id: number]: string } = { 0x10de: "nvidia", 0x8086: "intel", 0x1002: "amd" }

export const logEngine = (text: string) => console.info(`[ENGINE] ${text}`)

type HostEvents = Omit<EngineEvents, "log"> & { picture(picture: EnginePicture): void }

export class EngineHost {
    /** null while no engine runs */
    link: EngineLink | null = null
    private pictureSocket: net.Socket | null = null
    private pictures = { width: 0, every: 0 }
    private closing: Promise<void> | null = null // the last engine may still be closing its windows and pipes
    private gpu = "auto" // a text picture can only be handed over on the card FreeShow draws on

    constructor(
        private events: HostEvents,
        private clockOf: (video: number) => VideoClock
    ) {}

    /** pictures for the senders come through this pipe */
    readonly framesPipe = `${PIPE}-frames`

    /** before "add" */
    async ready() {
        if (this.gpu === "auto") {
            const info: any = await app.getGPUInfo("complete").catch(() => null)
            const used = info?.gpuDevice?.find((g: any) => g.active)
            this.gpu = VENDORS[used?.vendorId] || "auto"
        }
        while (this.closing) await this.closing
    }

    add(output: EngineOutput) {
        if (!this.link || this.link.ended) this.open("at" in output ? output.at : [0, 0])
        this.link!.add(output)
        logEngine(`output ${output.id} is shown by the engine on ${this.gpu}`)
    }

    /** ends the program after the last output; ready: see EngineLink */
    async remove(id: string, ready?: Promise<unknown>) {
        const link = this.link
        if (!link) return
        await link.remove(id, ready)
        if (link.ended && this.link === link) this.close()
    }

    setPictures(width: number, every: number) {
        this.pictures = { width, every }
        this.link?.setPictures(width, every)
    }

    /** FreeShow ends */
    quit() {
        this.link?.stop()
    }

    private close() {
        this.link = null
        this.dropPictures()
        const closing = wait(PAUSE_MS).then(() => {
            if (this.closing === closing) this.closing = null
        })
        this.closing = closing
    }

    private open(at: [number, number]) {
        const link: EngineLink = new EngineLink(
            { connect: () => net.connect(`\\\\.\\pipe\\${PIPE}`), launch: () => this.launch(at, link), kill: (pid) => this.kill(pid) },
            {
                ...this.events,
                connected: () => {
                    this.takePictures()
                    this.events.connected()
                },
                lost: () => {
                    this.dropPictures()
                    this.events.lost()
                },
                failed: (reason, lasting) => {
                    logEngine(`not used any more: ${reason}`)
                    this.close()
                    this.events.failed(reason, lasting)
                },
                log: logEngine
            },
            this.clockOf
        )
        this.link = link
        link.setPictures(this.pictures.width, this.pictures.every)
    }

    private kill(pid: number) {
        if (pid <= 0 || pid === process.pid) return
        try {
            process.kill(pid) // on Windows this ends it at once
        } catch (err) {
            logEngine(String(err))
        }
    }

    private launch(at: [number, number], link: EngineLink) {
        try {
            const stats = process.env.FS_ENGINE_STATS ? ["--stats", process.env.FS_ENGINE_STATS] : []
            const p = spawn(ENGINE_PROGRAM, [...stats, "--at", at.join(), "--pipe", PIPE, "--gpu", this.gpu, "--max-seconds", process.env.FS_ENGINE_MAX_SECONDS || "0", "--alone-seconds", String(ALONE_SECONDS)], { stdio: ["ignore", "ignore", "pipe"] })
            p.stderr?.on("data", (d) => logEngine(String(d).trim()))
            p.on("exit", (code) => link.exited(code))
            p.on("error", (err) => {
                logEngine(err.message)
                link.exited(null)
            })
            return true
        } catch (err) {
            logEngine(String(err))
            return false
        }
    }

    private takePictures() {
        this.dropPictures()
        const socket = net.connect(`\\\\.\\pipe\\${PIPE}-pictures`)
        this.pictureSocket = socket
        socket.on(
            "data",
            pictureReader(this.events.picture, () => socket.destroy(new Error("not a picture")))
        )
        // without them the pages play the file themselves
        socket.on("error", (err) => logEngine(`no small pictures: ${err.message}`))
    }

    private dropPictures() {
        this.pictureSocket?.destroy()
        this.pictureSocket = null
    }
}
