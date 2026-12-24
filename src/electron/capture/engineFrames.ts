import type { Duplex } from "node:stream"

// Takes finished pictures of an output from the native output engine (output/helpers/Engine.ts) for the network senders.
// They lie in shared memory; the pipe only says where. No Electron and no sender library in here, so it can be tested on its own.

export interface EngineFramesIO {
    connect(pipe: string): Duplex
    map(memory: string, bytes: number): void
    unmap(memory: string): void
    read(memory: string, offset: number, into: Buffer): Promise<unknown>
}
export type EngineFrameInfo = { width: number; height: number; fps: number }
export interface EngineFramesEvents<B extends { buf: Buffer }> {
    /** a buffer to read a picture into */
    buffer(id: string, bytes: number): B
    /** that buffer holds no picture after all */
    discard(id: string, buffer: B): void
    picture(id: string, buffer: B, info: EngineFrameInfo): void
    /** nothing new came: the last picture is due again */
    again(id: string): void
    log(text: string): void
}

type Ring = EngineFrameInfo & { memory: string; slotBytes: number; slots: number }

const RETRY_MS = 100

export class EngineFrames<B extends { buf: Buffer }> {
    private pipe = ""
    private socket: Duplex | null = null
    private retry: NodeJS.Timeout | null = null
    private rings = new Map<string, Ring>()
    private reading = new Map<string, Promise<void>>() // the last read of each output, so pictures stay in order
    private repeats = new Map<string, NodeJS.Timeout>()

    constructor(
        private io: EngineFramesIO,
        private events: EngineFramesEvents<B>
    ) {}

    /** stays connected to this pipe, also when another engine takes over; ids: the outputs that get pictures from it */
    connect(pipe: string, ids: string[]) {
        for (const [id, ring] of [...this.rings]) {
            if (ids.includes(id)) continue
            this.rings.delete(id)
            this.free(ring)
        }
        if (pipe === this.pipe) return
        this.disconnect()
        this.pipe = pipe
        this.open()
    }

    /** the last pictures are repeated until "forget" */
    disconnect() {
        this.pipe = ""
        if (this.retry) clearTimeout(this.retry)
        this.retry = null
        const socket = this.socket
        this.drop()
        socket?.end()
    }

    /** this output gets its pictures from elsewhere now, or has ended */
    forget(id: string) {
        clearTimeout(this.repeats.get(id))
        this.repeats.delete(id)
    }

    private open() {
        const pipe = this.pipe
        const socket = this.io.connect(pipe)
        let rest = ""
        let closed = false
        socket.on("connect", () => {
            if (this.pipe !== pipe) {
                socket.destroy()
                return
            }
            this.socket = socket
            this.say({ type: "hello", v: 2 })
        })
        socket.on("data", (data: Buffer | string) => {
            const lines = (rest + data.toString()).split("\n")
            rest = lines.pop() || ""
            if (this.socket === socket) for (const line of lines) this.receive(line)
        })
        const lost = () => {
            if (closed) return
            closed = true
            if (this.socket === socket) this.drop()
            if (this.pipe === pipe) this.retry = setTimeout(() => this.open(), RETRY_MS)
        }
        socket.on("error", lost)
        socket.on("close", lost)
    }

    private drop() {
        this.socket = null
        for (const ring of this.rings.values()) this.free(ring)
        this.rings.clear()
    }

    private free(ring: Ring) {
        try {
            this.io.unmap(ring.memory)
        } catch (err: any) {
            this.events.log(`could not free the pictures: ${err?.message}`)
        }
    }

    private say(message: any) {
        this.socket?.write(JSON.stringify(message) + "\n")
    }

    private receive(line: string) {
        let message: any
        try {
            message = JSON.parse(line)
        } catch {
            return
        }
        if (message.type === "frames") this.setRing(message)
        else if (message.type === "frame") {
            const { id, slot, memory } = message
            const ring = this.rings.get(id)
            // a stream that changed its size or its output has new memory
            if (!ring || memory !== ring.memory || !(slot >= 0 && slot < ring.slots)) return
            const previous = this.reading.get(id) || Promise.resolve()
            this.reading.set(
                id,
                previous.then(() => this.read(id, ring, slot))
            )
        }
    }

    private setRing({ id, memory, slotBytes, slots, width, height, fps }: Ring & { id: string }) {
        const old = this.rings.get(id)
        if (old?.memory === memory) {
            old.fps = fps
            return
        }
        if (old) this.free(old)
        this.rings.delete(id)
        try {
            this.io.map(memory, slotBytes * slots)
            this.rings.set(id, { memory, slotBytes, slots, width, height, fps })
        } catch (err: any) {
            this.events.log(`no pictures for ${id}: ${err?.message}`)
        }
    }

    private async read(id: string, ring: Ring, slot: number) {
        if (this.rings.get(id) !== ring) return
        const buffer = this.events.buffer(id, ring.slotBytes)
        let complete = false
        try {
            await this.io.read(ring.memory, slot * ring.slotBytes, buffer.buf)
            complete = true
        } catch {
            // the next one will do
        }
        // the engine or this stream may have ended meanwhile
        if (this.rings.get(id) !== ring) return this.events.discard(id, buffer)
        this.say({ type: "frameDone", id, slot, memory: ring.memory })
        if (!complete) return this.events.discard(id, buffer)
        this.events.picture(id, buffer, { width: ring.width, height: ring.height, fps: ring.fps })
        // on a busy PC they often come one and a half intervals apart; repeating then would send one too many
        this.repeatLater(id, 2500 / ring.fps, 1000 / ring.fps)
    }

    private repeatLater(id: string, wait: number, step: number) {
        clearTimeout(this.repeats.get(id))
        this.repeats.set(
            id,
            setTimeout(() => {
                this.repeatLater(id, step, step)
                this.events.again(id)
            }, wait)
        )
    }
}
