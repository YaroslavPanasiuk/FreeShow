import { PassThrough } from "node:stream"
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest"
import { EngineFrames } from "./engineFrames"

const RING = { type: "frames", id: "main", memory: "mem-1", slotBytes: 8, slots: 4, width: 2, height: 2, fps: 50 }

/** a stand-in for the engine; reads end when "finish" is called */
function setup({ up = true } = {}) {
    const said: any[] = []
    const seen: string[] = []
    const mapped = new Set<string>()
    const reads: { at: string; into: Buffer; finish: (failed?: boolean) => Promise<void> }[] = []
    let socket: any = null
    const state = { up, instant: true }
    const io = {
        connect(pipe: string) {
            const s: any = new PassThrough()
            s.write = (line: string) => (said.push(...line.trim().split("\n").map((l) => JSON.parse(l))), true)
            queueMicrotask(() => {
                if (!state.up) return s.emit("error", new Error("ENOENT")), s.emit("close")
                socket = s
                seen.push(`connected ${pipe}`)
                s.emit("connect")
            })
            return s
        },
        map: vi.fn((name: string) => void mapped.add(name)),
        unmap: vi.fn((name: string) => void mapped.delete(name)),
        read(name: string, offset: number, into: Buffer) {
            const mark = `${name}@${offset}`
            return new Promise<void>((resolve, reject) => {
                const finish = async (failed = false) => {
                    into.fill(offset / 8 + 1)
                    failed ? reject(new Error("gone")) : resolve()
                    await vi.advanceTimersByTimeAsync(0)
                }
                reads.push({ at: mark, into, finish })
                if (state.instant) void finish()
            })
        }
    }
    const events = {
        buffer: (_id: string, bytes: number) => ({ buf: Buffer.alloc(bytes) }),
        discard: vi.fn(),
        picture: vi.fn((id: string, b: { buf: Buffer }, p: any) => void seen.push(`${id} ${b.buf[0]} ${p.width}x${p.height}@${p.fps}`)),
        again: vi.fn((id: string) => void seen.push(`again ${id}`)),
        log: vi.fn()
    }
    const frames = new EngineFrames(io, events)
    const say = async (m: any) => {
        if (m.type === "frame") m = { memory: "mem-1", ...m }
        socket.emit("data", JSON.stringify(m) + "\n")
        await vi.advanceTimersByTimeAsync(0)
    }
    const lose = () => socket.emit("close")
    return { frames, io, events, said, seen, reads, mapped, state, say, lose, socket: () => socket }
}

describe("EngineFrames", () => {
    beforeEach(() => void vi.useFakeTimers())
    afterEach(() => void vi.useRealTimers())
    const wait = (ms: number) => vi.advanceTimersByTimeAsync(ms)

    it("reads a picture completely before it gives the place back", async () => {
        const t = setup()
        t.frames.connect("engine-frames", ["main"])
        await wait(0)
        expect(t.said).toEqual([{ type: "hello", v: 2 }])
        t.state.instant = false
        await t.say(RING)
        expect(t.io.map).toHaveBeenCalledWith("mem-1", 32)
        await t.say({ type: "frame", id: "main", slot: 2 })
        expect(t.reads.map((r) => r.at)).toEqual(["mem-1@16"])
        expect(t.said).toHaveLength(1)
        expect(t.events.picture).not.toHaveBeenCalled()
        await t.reads[0].finish()
        expect(t.said[1]).toEqual({ type: "frameDone", id: "main", slot: 2, memory: "mem-1" })
        expect(t.seen).toEqual(["connected engine-frames", "main 3 2x2@50"])
    })

    it("keeps the pictures in order, one read at a time", async () => {
        const t = setup()
        t.frames.connect("e", ["main"])
        await wait(0)
        t.state.instant = false
        await t.say(RING)
        await t.say({ type: "frame", id: "main", slot: 0 })
        await t.say({ type: "frame", id: "main", slot: 1 })
        expect(t.reads).toHaveLength(1)
        await t.reads[0].finish()
        await t.reads[1].finish()
        expect(t.seen.slice(1)).toEqual(["main 1 2x2@50", "main 2 2x2@50"])
    })

    it("gives a place back when reading fails", async () => {
        const t = setup()
        t.frames.connect("e", ["main"])
        await wait(0)
        t.state.instant = false
        await t.say(RING)
        await t.say({ type: "frame", id: "main", slot: 1 })
        await t.reads[0].finish(true)
        expect(t.said.at(-1)).toEqual({ type: "frameDone", id: "main", slot: 1, memory: "mem-1" })
        expect(t.events.discard).toHaveBeenCalledTimes(1)
        expect(t.events.picture).not.toHaveBeenCalled()
    })

    it("goes on after a read that could not even begin", async () => {
        const t = setup()
        t.frames.connect("e", ["main"])
        await wait(0)
        await t.say(RING)
        vi.spyOn(t.io, "read").mockImplementationOnce(() => {
            throw new Error("being released")
        })
        await t.say({ type: "frame", id: "main", slot: 0 })
        await t.say({ type: "frame", id: "main", slot: 1 })
        expect(t.seen.at(-1)).toBe("main 2 2x2@50")
    })

    it("changes to new memory and frees the old; a new rate keeps it", async () => {
        const t = setup()
        t.frames.connect("e", ["main"])
        await wait(0)
        await t.say(RING)
        await t.say({ ...RING, fps: 1 })
        expect(t.io.map).toHaveBeenCalledTimes(1)
        await t.say({ ...RING, memory: "mem-2" })
        expect([...t.mapped]).toEqual(["mem-2"])
        // said before the change
        await t.say({ type: "frame", id: "main", slot: 0 })
        expect(t.reads).toHaveLength(0)
        await t.say({ type: "frame", id: "main", slot: 0, memory: "mem-2" })
        expect(t.reads[0].at).toBe("mem-2@0")
        await t.say({ type: "frame", id: "nobody", slot: 0 })
        expect(t.reads).toHaveLength(1)
    })

    it("repeats the last picture when nothing new comes, until it is told to forget it", async () => {
        const t = setup()
        t.frames.connect("e", ["main"])
        await wait(0)
        await t.say(RING)
        await wait(200)
        expect(t.events.again).not.toHaveBeenCalled() // nothing to repeat yet
        await t.say({ type: "frame", id: "main", slot: 0 })
        await wait(49)
        expect(t.events.again).not.toHaveBeenCalled()
        await t.say({ type: "frame", id: "main", slot: 1 })
        await wait(49)
        expect(t.events.again).not.toHaveBeenCalled()
        await wait(101)
        expect(t.events.again).toHaveBeenCalledTimes(6)
        t.frames.forget("main")
        await wait(200)
        expect(t.events.again).toHaveBeenCalledTimes(6)
    })

    it("sends nothing twice when pictures only come unevenly", async () => {
        const t = setup()
        t.frames.connect("engine-frames", ["main"])
        await wait(0)
        await t.say(RING)
        // 50 a second on average, as they arrive on a busy PC
        for (let i = 0; i < 100; i++) {
            await t.say({ type: "frame", id: "main", slot: i % 3 })
            await wait(i % 2 ? 6 : 34)
        }
        expect(t.events.picture).toHaveBeenCalledTimes(100)
        expect(t.events.again).not.toHaveBeenCalled()
    })

    it("frees the memory when the engine is lost, goes on repeating and comes back to a new engine", async () => {
        const t = setup()
        t.frames.connect("e", ["main"])
        await wait(0)
        await t.say(RING)
        await t.say({ type: "frame", id: "main", slot: 0 })
        t.state.up = false
        t.lose()
        expect(t.mapped.size).toBe(0)
        await wait(1000)
        expect(t.events.again.mock.calls.length).toBeGreaterThan(45)
        t.state.up = true
        await wait(150)
        await t.say({ ...RING, memory: "mem-9" })
        await t.say({ type: "frame", id: "main", slot: 3, memory: "mem-9" })
        expect(t.seen.at(-1)).toBe("main 4 2x2@50")
    })

    it("a read that ends after the engine has gone gives no picture", async () => {
        const t = setup()
        t.frames.connect("e", ["main"])
        await wait(0)
        t.state.instant = false
        await t.say(RING)
        await t.say({ type: "frame", id: "main", slot: 0 })
        t.lose()
        await t.reads[0].finish()
        expect(t.events.picture).not.toHaveBeenCalled()
        expect(t.events.discard).toHaveBeenCalledTimes(1)
    })

    it("disconnecting ends the attempts too", async () => {
        const t = setup({ up: false })
        t.frames.connect("e", ["main"])
        await wait(250)
        t.frames.disconnect()
        t.state.up = true
        await wait(1000)
        expect(t.seen).toEqual([])
        t.frames.connect("f", ["main"])
        await wait(0)
        expect(t.seen).toEqual(["connected f"])
        t.frames.connect("f", ["main"]) // the same again changes nothing
        await wait(0)
        expect(t.seen).toEqual(["connected f"])
    })

    it("ignores what it cannot read", async () => {
        const t = setup()
        t.frames.connect("e", ["main"])
        await wait(0)
        t.socket().emit("data", "nonsense\n")
        t.io.map.mockImplementationOnce(() => {
            throw new Error("too small")
        })
        await t.say(RING)
        await t.say({ type: "frame", id: "main", slot: 0 })
        expect(t.reads).toHaveLength(0)
        expect(t.events.log).toHaveBeenCalled()
    })

    it("frees the memory of outputs that no longer get pictures, and repeats their last one", async () => {
        const t = setup()
        t.frames.connect("e", ["main", "b"])
        await wait(0)
        await t.say(RING)
        await t.say({ ...RING, id: "b", memory: "mem-b" })
        await t.say({ type: "frame", id: "main", slot: 0 })
        t.frames.connect("e", ["b"])
        expect([...t.mapped]).toEqual(["mem-b"])
        expect(t.seen.filter((s) => s.startsWith("connected"))).toHaveLength(1)
        await t.say({ type: "frame", id: "main", slot: 1 })
        expect(t.events.picture).toHaveBeenCalledTimes(1)
        await wait(100)
        expect(t.events.again).toHaveBeenCalledWith("main")
    })
})
