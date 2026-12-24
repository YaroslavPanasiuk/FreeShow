import type { EngineStream } from "./EngineStreams"
import type { Duplex } from "node:stream"
import type { LayerClock } from "./EngineClock"

// Talks to the native output engine over its named pipe. No Electron in here, so it can be tested on its own.

export interface EngineIO {
    /** opens the pipe; emits "connect", or "error" when no engine is listening */
    connect(): Duplex
    /** starts the program; false when it could not be started */
    launch(): boolean
}
export interface EngineEvents {
    /** a new connection: the engine knows the scene but has no text yet */
    connected(): void
    /** the connection broke; a new one or "failed" follows */
    lost(): void
    /** its window is on screen with a complete picture */
    shown(): void
    /** the first frame of this video is on screen */
    playing(id: number): void
    /** the engine cannot be used; called once, nothing is sent afterwards */
    failed(reason: string): void
    log(text: string): void
}
/** a background video; layers are bottom to top */
export type EngineLayer = LayerClock & { id: number; path: string; alpha: number }

export interface EngineTexture {
    release(): void
}

const RETRY_MS = 100
const ANSWER_WITHIN_MS = 5000
const RELEASE_AFTER_MS = 1000
const MAX_IN_FLIGHT = 2
const HAND_BACK_WITHIN_MS = 1500
// one crash is repaired, the second within a minute is not
const STARTS_ALLOWED = 2
const STARTS_WINDOW_MS = 60_000
const NO_STREAMS = JSON.stringify({ type: "frames", streams: [] })

export class EngineLink {
    private socket: Duplex | null = null
    private scene: { key: string; layers: EngineLayer[]; fill: number[]; at: number } | null = null
    private alpha = "" // waits until the engine has read what came before
    private pictures = ""
    private streams = NO_STREAMS
    private seq = 0
    private held = new Map<number, { texture: EngineTexture; timer: NodeJS.Timeout }>()
    private waiting: { texture: EngineTexture; handle: string; width: number; height: number } | null = null
    private starts: number[] = []
    private retry: NodeJS.Timeout | null = null
    private stopped = false
    private running = false // a program this link started
    private lostAt = Infinity // since when there is no connection

    constructor(
        private io: EngineIO,
        private events: EngineEvents,
        /** where FreeShow is now, for an engine that starts again */
        private clockOf: (id: number) => LayerClock
    ) {
        this.connect()
    }

    /** at: when the page read the opacities, in ms */
    setScene(layers: EngineLayer[], fill: number[], at: number) {
        const key = JSON.stringify([layers.map((l) => [l.id, l.path, l.alpha]), fill])
        if (key === this.scene?.key) return
        this.scene = { key, layers, fill, at }
        this.alpha = ""
        this.writeScene()
    }

    /** opacities during a fade; only the newest ones matter */
    setAlpha(at: number, values: [number, number][]) {
        if (!this.scene) return
        for (const [id, alpha] of values) {
            const layer = this.scene.layers.find((l) => l.id === id)
            if (layer) layer.alpha = alpha
        }
        this.scene.key = ""
        this.scene.at = at
        const line = JSON.stringify({ type: "alpha", at, values })
        if (this.socket?.writableNeedDrain) this.alpha = line
        else this.write(line)
    }

    setClock(id: number, clock: LayerClock, jump: boolean) {
        this.write(JSON.stringify({ type: "clock", id, ...clock, jump }))
    }

    /** small copies of the video, this wide and at least so many ms apart */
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
    sendText(texture: EngineTexture, handle: string, width: number, height: number) {
        if (!this.socket) return texture.release()
        if (this.held.size >= MAX_IN_FLIGHT) {
            // only the newest picture matters
            this.waiting?.texture.release()
            this.waiting = { texture, handle, width, height }
            return
        }
        const seq = ++this.seq
        this.held.set(seq, { texture, timer: setTimeout(() => this.release(seq), RELEASE_AFTER_MS) })
        this.write(JSON.stringify({ type: "text", seq, handle, width, height }))
    }

    /** ends the engine too; with ready it stays on screen until then, but not for long */
    async stop(ready?: Promise<unknown>) {
        if (this.stopped) return
        const socket = this.socket
        if (ready && socket) {
            // nothing else is sent or reported
            this.end(false)
            await Promise.race([ready, new Promise((r) => setTimeout(r, HAND_BACK_WITHIN_MS))])
            if (!socket.destroyed) socket.write(JSON.stringify({ type: "quit" }) + "\n")
            socket.end()
            return
        }
        this.write(JSON.stringify({ type: "quit" }))
        this.end()
    }

    private end(close = true) {
        this.stopped = true
        if (this.retry) clearTimeout(this.retry)
        const socket = this.socket
        this.dropConnection()
        if (close) socket?.end()
    }

    private fail(reason: string) {
        if (this.stopped) return
        this.write(JSON.stringify({ type: "quit" }))
        this.end()
        this.events.failed(reason)
    }

    private writeScene() {
        if (!this.scene) return
        const { layers, fill, at } = this.scene
        this.write(JSON.stringify({ type: "scene", at, layers: layers.map((l) => ({ ...l, ...this.clockOf(l.id) })), fill }))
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
            this.write(JSON.stringify({ type: "hello", v: 1 }))
            this.writeScene()
            if (this.pictures) this.write(this.pictures)
            if (this.streams !== NO_STREAMS) this.write(this.streams)
            this.events.connected()
        })
        socket.on("drain", () => {
            if (this.alpha && this.socket === socket) this.write(this.alpha)
            this.alpha = ""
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
            if (!this.running && !this.launch()) return
            if (Date.now() - this.lostAt > ANSWER_WITHIN_MS) return this.fail("it does not answer")
            this.retry = setTimeout(() => this.connect(), RETRY_MS)
        }
        socket.on("error", lost)
        socket.on("close", lost)
    }

    private launch(): boolean {
        const now = Date.now()
        this.starts = this.starts.filter((t) => now - t < STARTS_WINDOW_MS)
        if (this.starts.length >= STARTS_ALLOWED) return this.fail("it stopped twice within a minute"), false
        this.starts.push(now)
        this.lostAt = now
        this.running = true
        if (!this.io.launch()) return this.fail("it could not be started"), false
        return true
    }

    /** the program this link started has ended */
    exited(code: number | null) {
        this.running = false
        this.events.log(`engine ended with ${code}`)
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
            if (msg.error === "other-gpu") this.fail("FreeShow draws on another graphics card")
            else if (msg.error) this.events.log(`text refused: ${msg.error}`)
        } else if (msg.type === "shown") this.events.shown()
        else if (msg.type === "playing") this.events.playing(msg.id)
        else if (msg.type === "hello") this.events.log(`connected, drawing on ${msg.gpu}`)
        else if (msg.type === "error") {
            this.events.log(`${msg.what}: ${msg.message}`)
            // the normal window plays more formats; never leave the screen without the video
            if (msg.what === "video") this.fail(msg.message)
        }
    }

    private release(seq: number) {
        const h = this.held.get(seq)
        if (!h) return
        this.held.delete(seq)
        clearTimeout(h.timer)
        h.texture.release()
        const next = this.waiting
        this.waiting = null
        if (next) this.sendText(next.texture, next.handle, next.width, next.height)
    }

    private dropConnection() {
        this.socket = null
        this.alpha = ""
        this.waiting?.texture.release()
        this.waiting = null
        for (const seq of [...this.held.keys()]) this.release(seq)
    }
}
