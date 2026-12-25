import type { Duplex } from "node:stream"
import type { EngineLook } from "./EngineLook"
import type { EngineStream } from "./EngineStreams"
import type { VideoClock } from "./EngineVideos"

// Talks to the native output engine over its named pipe. No Electron in here, so it can be tested on its own.

export interface EngineIO {
    /** opens the pipe; emits "connect", or "error" when no engine is listening */
    connect(): Duplex
    /** starts the program; false when it could not be started */
    launch(): boolean
    /** ends a program that stands still */
    kill(pid: number): void
}
export interface EngineEvents {
    /** a new connection: the engine knows the scenes but has no text yet */
    connected(): void
    /** the connection broke; a new one or "failed" follows */
    lost(): void
    /** this output is on screen with a complete picture */
    shown(output: string): void
    /** the first frame of this layer's video is on screen */
    playing(output: string, layer: number): void
    /** the engine cannot play this video; the others go on */
    videoFailed(video: number, reason: string): void
    /** the engine cannot show this output; the others go on */
    outputFailed(output: string, reason: string): void
    /** the engine cannot be used; called once, nothing is sent afterwards; lasting: another try would end the same way */
    failed(reason: string, lasting: boolean): void
    log(text: string): void
}
/** the screen with this pixel, or a picture without a screen */
export type EngineOutput = { id: string; at: [number, number] } | { id: string; size: [number, number]; fps: number }
/** layers are bottom to top; video: its number (EngineVideos.ts) */
export type EngineLayer = { id: number; video: number; path: string; alpha: number; look: EngineLook }

export interface EngineTexture {
    release(): void
}

type Text = { texture: EngineTexture; handle: string; width: number; height: number }
type Entry = {
    output: EngineOutput
    scene: { key: string; layers: EngineLayer[]; fill: number[]; at: number } | null
    alpha: string // waits until the engine has read what came before
    waiting: Text | null
    leaving: (() => void) | null // it stays on screen until this is called; nothing is sent or reported any more
}

const RETRY_MS = 100
const ANSWER_WITHIN_MS = 5000
const RELEASE_AFTER_MS = 1000
const MAX_IN_FLIGHT = 2 // for each output
const HAND_BACK_WITHIN_MS = 1500
// one crash is repaired, the second within a minute is not
const STARTS_ALLOWED = 2
const STARTS_WINDOW_MS = 60_000
// The engine ends with this code when the graphics driver was reset. The driver needs a moment, and this is not the engine's fault.
const DEVICE_LOST = 6
const DRIVER_BACK_WITHIN_MS = 15_000
const DRIVER_RETRY_MS = 1000
const DRIVER_LOSSES_ALLOWED = 3 // within STARTS_WINDOW_MS
// An engine that stands still keeps its connection. So it is asked, and tells how long each output has not moved.
const ASK_EVERY_MS = 1000
const SILENT_MS = 3000
const STANDS_MS = 2500 // twice in a row
const KILLED_PAUSE_MS = 500
const NO_STREAMS = JSON.stringify({ type: "frames", streams: [] })

export class EngineLink {
    private socket: Duplex | null = null
    private entries = new Map<string, Entry>()
    private pictures = ""
    private streams = NO_STREAMS
    private seq = 0
    private held = new Map<number, { output: string; texture: EngineTexture; timer: NodeJS.Timeout }>()
    private starts: number[] = []
    private retry: NodeJS.Timeout | null = null
    private stopped = false
    private running = false // a program this link started
    private lostAt = Infinity // since when there is no connection
    private launchedAt = -Infinity
    private driverLosses: number[] = []
    private asking: NodeJS.Timeout | null = null
    private askedAt = 0
    private heardAt = 0
    private standing = new Map<string, number>() // answers in a row
    private pid = 0
    private killed = { pid: 0, at: -Infinity }

    constructor(
        private io: EngineIO,
        private events: EngineEvents,
        /** where FreeShow is now in this video, for an engine that starts again */
        private clockOf: (video: number) => VideoClock
    ) {
        this.connect()
    }

    /** the last output has gone, or the engine cannot be used */
    get ended() {
        return this.stopped
    }

    add(output: EngineOutput) {
        this.entries.get(output.id)?.leaving?.()
        this.entries.set(output.id, { output, scene: null, alpha: "", waiting: null, leaving: null })
        this.writeOutputs()
    }

    /** the engine ends with its last output; with ready the output stays on screen until then, but not for long */
    async remove(id: string, ready?: Promise<unknown>) {
        const entry = this.entries.get(id)
        if (!entry || entry.leaving) return
        this.dropText(entry)
        if (ready && this.socket) {
            await new Promise<void>((resolve) => {
                entry.leaving = resolve
                void ready.finally(resolve)
                setTimeout(resolve, HAND_BACK_WITHIN_MS)
            })
        }
        // it may have come back meanwhile
        if (this.stopped || this.entries.get(id) !== entry) return
        this.entries.delete(id)
        if (this.entries.size) this.writeOutputs()
        else this.stop()
    }

    /** at: when the page read the opacities, in ms */
    setScene(id: string, layers: EngineLayer[], fill: number[], at: number) {
        const entry = this.active(id)
        if (!entry) return
        const key = JSON.stringify([layers.map((l) => [l.id, l.video, l.path, l.alpha, l.look]), fill])
        if (key === entry.scene?.key) return
        entry.scene = { key, layers, fill, at }
        entry.alpha = ""
        this.writeScene(entry)
    }

    /** opacities during a fade; only the newest ones matter */
    setAlpha(id: string, at: number, values: [number, number][]) {
        const entry = this.active(id)
        if (!entry?.scene) return
        for (const [layerId, alpha] of values) {
            const layer = entry.scene.layers.find((l) => l.id === layerId)
            if (layer) layer.alpha = alpha
        }
        entry.scene.key = ""
        entry.scene.at = at
        const line = JSON.stringify({ type: "alpha", output: id, at, values })
        if (this.socket?.writableNeedDrain) entry.alpha = line
        else this.write(line)
    }

    /** the same layers show other numbers now */
    setNumbers(id: string, numbers: Map<number, number>) {
        const entry = this.active(id)
        if (!entry?.scene) return
        for (const layer of entry.scene.layers) layer.video = numbers.get(layer.id) ?? layer.video
        entry.scene.key = ""
        entry.alpha = ""
        this.writeScene(entry)
    }

    setClock(video: number, clock: VideoClock, jump: boolean) {
        this.write(JSON.stringify({ type: "clock", id: video, ...clock, jump }))
    }

    /** small copies of the videos, this wide and at least so many ms apart */
    setPictures(width: number, every: number) {
        const pictures = JSON.stringify({ type: "pictures", width, every })
        if (pictures === this.pictures) return
        this.pictures = pictures
        this.write(pictures)
    }

    /** outputs whose senders need the finished picture */
    setStreams(streams: EngineStream[]) {
        const wish = JSON.stringify({ type: "frames", streams })
        if (wish === this.streams) return
        this.streams = wish
        this.write(wish)
    }

    /** takes over the texture and releases it exactly once */
    sendText(id: string, texture: EngineTexture, handle: string, width: number, height: number) {
        const entry = this.active(id)
        if (!this.socket || !entry) return texture.release()
        if ([...this.held.values()].filter((h) => h.output === id).length >= MAX_IN_FLIGHT) {
            // only the newest picture matters
            entry.waiting?.texture.release()
            entry.waiting = { texture, handle, width, height }
            return
        }
        const seq = ++this.seq
        this.held.set(seq, { output: id, texture, timer: setTimeout(() => this.release(seq), RELEASE_AFTER_MS) })
        this.write(JSON.stringify({ type: "text", output: id, seq, handle, width, height }))
    }

    /** ends the engine with all its outputs */
    stop() {
        if (this.stopped) return
        this.write(JSON.stringify({ type: "quit" }))
        this.stopped = true
        if (this.retry) clearTimeout(this.retry)
        const socket = this.socket
        this.dropConnection()
        socket?.end()
    }

    private fail(reason: string, lasting = false) {
        if (this.stopped) return
        this.stop()
        this.events.failed(reason, lasting)
    }

    private active(id: string) {
        const entry = this.entries.get(id)
        return entry?.leaving ? undefined : entry
    }

    private writeOutputs() {
        this.write(JSON.stringify({ type: "outputs", outputs: [...this.entries.values()].map((e) => e.output) }))
    }

    private writeScene({ output, scene }: Entry) {
        if (!scene) return
        const { layers, fill, at } = scene
        const videos = [...new Map(layers.map((l) => [l.video, l.path]))].map(([id, path]) => ({ id, path, ...this.clockOf(id) }))
        this.write(JSON.stringify({ type: "scene", output: output.id, at, fill, layers: layers.map(({ id, video, alpha, look }) => ({ id, video, alpha, ...look })), videos }))
    }

    private write(line: string) {
        this.socket?.write(line + "\n")
    }

    private connect() {
        if (this.stopped) return
        const socket = this.io.connect()
        let rest = ""
        let closed = false
        socket.on("connect", () => {
            if (this.stopped) {
                socket.destroy()
                return
            }
            this.socket = socket
            this.lostAt = Infinity
            this.write(JSON.stringify({ type: "hello", v: 2 }))
            this.writeOutputs()
            for (const entry of this.entries.values()) this.writeScene(entry)
            if (this.pictures) this.write(this.pictures)
            if (this.streams !== NO_STREAMS) this.write(this.streams)
            this.events.connected()
        })
        socket.on("drain", () => {
            for (const entry of this.entries.values()) {
                if (entry.alpha && this.socket === socket) this.write(entry.alpha)
                entry.alpha = ""
            }
        })
        socket.on("data", (data: Buffer | string) => {
            const lines = (rest + data.toString()).split("\n")
            rest = lines.pop() || ""
            for (const line of lines) this.receive(line)
        })
        const lost = () => {
            if (closed) return
            closed = true
            const wasConnected = this.socket === socket
            if (wasConnected) this.dropConnection()
            if (this.stopped) return
            if (wasConnected) this.events.lost()
            if (this.lostAt === Infinity) this.lostAt = Date.now()
            const pause = this.running ? 0 : this.pauseBeforeLaunch()
            if (pause > 0) {
                this.retry = setTimeout(() => this.connect(), pause)
                return
            }
            if (!this.running && !this.launch()) return
            if (Date.now() - this.lostAt > ANSWER_WITHIN_MS) return this.fail("it does not answer")
            this.retry = setTimeout(() => this.connect(), RETRY_MS)
        }
        socket.on("error", lost)
        socket.on("close", lost)
    }

    private launch(): boolean {
        const now = Date.now()
        this.driverLosses = this.driverLosses.filter((t) => now - t < STARTS_WINDOW_MS)
        if (this.driverLosses.length > DRIVER_LOSSES_ALLOWED) return (this.fail("the graphics driver failed several times"), false)
        if (!this.driverResets(now)) {
            this.starts = this.starts.filter((t) => now - t < STARTS_WINDOW_MS)
            if (this.starts.length >= STARTS_ALLOWED) return (this.fail("it stopped twice within a minute"), false)
            this.starts.push(now)
        }
        this.launchedAt = now
        this.lostAt = now
        this.running = true
        if (!this.io.launch()) return (this.fail("it could not be started", true), false)
        return true
    }

    /** the program this link started has ended */
    exited(code: number | null) {
        this.running = false
        if (code === DEVICE_LOST) this.driverLosses.push(Date.now())
        this.events.log(`engine ended with ${code}`)
    }

    private driverResets(now: number) {
        return now - (this.driverLosses.at(-1) ?? -Infinity) < DRIVER_BACK_WITHIN_MS
    }

    private pauseBeforeLaunch() {
        const now = Date.now()
        // the one that was ended may still hold the pipe
        return Math.max(this.killed.at + KILLED_PAUSE_MS - now, this.driverResets(now) ? this.launchedAt + DRIVER_RETRY_MS - now : 0)
    }

    private watch(pid: number) {
        this.pid = pid
        this.askedAt = this.heardAt = Date.now()
        this.asking = setInterval(() => this.ask(), ASK_EVERY_MS)
    }

    private unwatch() {
        if (this.asking) clearInterval(this.asking)
        this.asking = null
        this.standing.clear()
    }

    private ask() {
        const now = Date.now()
        // FreeShow itself was busy, or the PC was asleep: the answers may still wait to be read
        if (now - this.askedAt > 2 * ASK_EVERY_MS) {
            this.heardAt = now
            this.standing.clear()
        } else if (now - this.heardAt >= SILENT_MS) return this.end("it does not answer")
        this.askedAt = now
        this.write(JSON.stringify({ type: "ping" }))
    }

    /** idle: ms since each output last moved */
    private answered(idle: { [output: string]: number }) {
        if (!this.asking) return
        this.heardAt = Date.now()
        for (const [output, ms] of Object.entries(idle || {})) {
            const times = ms > STANDS_MS ? (this.standing.get(output) || 0) + 1 : 0
            this.standing.set(output, times)
            if (times >= 2) return this.end(`output ${output} stands still`)
        }
    }

    // a new one follows, as after a crash
    private end(reason: string) {
        this.events.log(`engine is ended: ${reason}`)
        const socket = this.socket
        this.unwatch()
        this.killed = { pid: this.pid, at: Date.now() }
        this.io.kill(this.pid)
        if (this.socket === socket) socket?.destroy()
    }

    private receive(line: string) {
        let msg: any
        try {
            msg = JSON.parse(line)
        } catch {
            return
        }
        if (msg.type === "textDone") {
            this.release(msg.seq)
            if (msg.error === "other-gpu") this.fail("FreeShow draws on another graphics card", true)
            else if (msg.error) this.events.log(`text refused: ${msg.error}`)
        } else if (msg.type === "shown") {
            if (this.active(msg.output)) this.events.shown(msg.output)
        } else if (msg.type === "playing") {
            if (this.active(msg.output)) this.events.playing(msg.output, msg.id)
        } else if (msg.type === "pong") this.answered(msg.idle)
        else if (msg.type === "hello") {
            this.events.log(`connected, drawing on ${msg.gpu}`)
            if (!Number.isInteger(msg.pid) || this.asking) return
            if (msg.pid === this.killed.pid && Date.now() - this.killed.at < STARTS_WINDOW_MS) return this.fail("it hangs and cannot be ended")
            this.watch(msg.pid)
        } else if (msg.type === "error") {
            this.events.log(`${msg.what}: ${msg.message}`)
            // the normal window plays more formats; never leave a screen without its picture
            if (msg.what === "video") this.events.videoFailed(msg.video, msg.message)
            else if (msg.what === "output" && this.active(msg.output)) this.events.outputFailed(msg.output, msg.message)
        }
    }

    private release(seq: number) {
        const h = this.held.get(seq)
        if (!h) return
        this.held.delete(seq)
        clearTimeout(h.timer)
        h.texture.release()
        const entry = this.entries.get(h.output)
        const next = entry?.waiting
        if (!next) return
        entry!.waiting = null
        this.sendText(h.output, next.texture, next.handle, next.width, next.height)
    }

    private dropText(entry: Entry) {
        entry.waiting?.texture.release()
        entry.waiting = null
    }

    private dropConnection() {
        this.socket = null
        this.unwatch()
        for (const [id, entry] of [...this.entries]) {
            entry.alpha = ""
            this.dropText(entry)
            if (!entry.leaving) continue
            // it is gone from the screen already
            this.entries.delete(id)
            entry.leaving()
        }
        for (const seq of [...this.held.keys()]) this.release(seq)
        if (!this.entries.size) this.stopped = true
    }
}
