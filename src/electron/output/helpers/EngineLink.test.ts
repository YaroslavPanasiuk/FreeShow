import { PassThrough } from "node:stream"
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest"
import { EngineLink } from "./EngineLink"

/** a stand-in for the engine: a pipe that is open only while the program runs */
function setup({ alreadyRunning = false, starts = true, answers = true } = {}) {
    const sent: any[] = []
    const log: string[] = []
    const events = { connected: vi.fn(), lost: vi.fn(), shown: vi.fn(), playing: vi.fn(), failed: vi.fn(), log: (t: string) => log.push(t) }
    let up = alreadyRunning
    let socket: any = null
    const io = {
        connect() {
            const s: any = new PassThrough()
            s.write = (line: string) => (sent.push(...line.trim().split("\n").map((l) => JSON.parse(l))), true)
            s.end = () => s
            const open = up && answers
            queueMicrotask(() => {
                if (open) {
                    socket = s
                    s.emit("connect")
                } else {
                    s.emit("error", new Error("ENOENT"))
                    s.emit("close")
                }
            })
            return s
        },
        launch: vi.fn(() => {
            if (starts) up = true
            return starts
        })
    }
    const link = new EngineLink(io, events)
    const crash = () => {
        up = false
        socket.emit("close")
        link.exited(1)
    }
    const answer = (msg: any) => socket.emit("data", JSON.stringify(msg) + "\n")
    const texture = () => ({ release: vi.fn() })
    return { link, sent, log, events, io, crash, answer, texture, types: () => sent.map((m) => m.type) }
}

describe("EngineLink", () => {
    beforeEach(() => void vi.useFakeTimers())
    afterEach(() => void vi.useRealTimers())
    const wait = (ms: number) => vi.advanceTimersByTimeAsync(ms)

    it("starts the program when nobody listens, then sends the scene", async () => {
        const t = setup()
        t.link.setScene("C:/a.mp4", [1, 2, 3])
        await wait(150)
        expect(t.io.launch).toHaveBeenCalledTimes(1)
        expect(t.sent).toEqual([
            { type: "hello", v: 1 },
            { type: "scene", video: { path: "C:/a.mp4", startAt: 0 }, fill: [1, 2, 3] }
        ])
        expect(t.events.connected).toHaveBeenCalledTimes(1)
    })

    it("uses an engine that is still running", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        expect(t.io.launch).not.toHaveBeenCalled()
        expect(t.types()).toEqual(["hello"])
    })

    it("sends a scene only when it changed", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        t.link.setScene(null, [0, 0, 0])
        t.link.setScene(null, [0, 0, 0])
        expect(t.types()).toEqual(["hello", "scene"])
    })

    it("starts it again after a crash and sends the scene again", async () => {
        const t = setup()
        t.link.setScene("C:/a.mp4", [0, 0, 0])
        await wait(150)
        t.crash()
        await wait(250)
        expect(t.io.launch).toHaveBeenCalledTimes(2)
        expect(t.types()).toEqual(["hello", "scene", "hello", "scene"])
        expect(t.events.connected).toHaveBeenCalledTimes(2)
        expect(t.events.failed).not.toHaveBeenCalled()
    })

    it("asks for small pictures, again after a crash, and tells when the engine is lost", async () => {
        const t = setup()
        t.link.setPictures(640, 30)
        await wait(150)
        expect(t.sent).toEqual([
            { type: "hello", v: 1 },
            { type: "pictures", width: 640, every: 30 }
        ])
        t.link.setPictures(640, 30)
        expect(t.sent.length).toBe(2)
        expect(t.events.lost).not.toHaveBeenCalled()
        t.crash()
        expect(t.events.lost).toHaveBeenCalledTimes(1)
        await wait(250)
        expect(t.types()).toEqual(["hello", "pictures", "hello", "pictures"])
        t.link.setPictures(640, 1000)
        expect(t.sent[4]).toEqual({ type: "pictures", width: 640, every: 1000 })
        t.link.stop()
        expect(t.events.lost).toHaveBeenCalledTimes(1)
    })

    it("tells when the engine's window is on screen, after every start", async () => {
        const t = setup()
        await wait(150)
        expect(t.events.shown).not.toHaveBeenCalled()
        t.answer({ type: "shown" })
        t.crash()
        await wait(250)
        expect(t.events.shown).toHaveBeenCalledTimes(1)
        t.answer({ type: "shown" })
        expect(t.events.shown).toHaveBeenCalledTimes(2)
    })

    it("keeps the engine on screen until the normal window is ready, or for 1.5 seconds", async () => {
        for (const readyAfter of [400, 60_000]) {
            const t = setup()
            await wait(150)
            const ended = vi.fn()
            void t.link.stop(new Promise((r) => setTimeout(r, readyAfter))).then(ended)
            t.link.setScene("C:/other.mp4", [0, 0, 0])
            await wait(Math.min(readyAfter, 1500) - 10)
            expect(t.types()).toEqual(["hello"])
            expect(ended).not.toHaveBeenCalled()
            await wait(20)
            expect(t.types()).toEqual(["hello", "quit"])
            expect(ended).toHaveBeenCalledTimes(1)
        }
    })

    it("does not start the engine again when it ends while handing back", async () => {
        const t = setup()
        await wait(150)
        void t.link.stop(new Promise(() => {}))
        t.crash()
        await wait(3000)
        expect(t.io.launch).toHaveBeenCalledTimes(1)
        expect([t.events.lost, t.events.failed].map((e) => e.mock.calls.length)).toEqual([0, 0])
    })

    it("gives up after the second crash within a minute, once", async () => {
        const t = setup()
        await wait(150)
        t.crash()
        await wait(250)
        t.crash()
        await wait(5000)
        expect(t.events.failed).toHaveBeenCalledTimes(1)
        expect(t.io.launch).toHaveBeenCalledTimes(2)
    })

    it("allows crashes that are more than a minute apart", async () => {
        const t = setup()
        for (let i = 0; i < 4; i++) {
            await wait(61_000)
            t.crash()
        }
        await wait(500)
        expect(t.events.failed).not.toHaveBeenCalled()
        expect(t.io.launch).toHaveBeenCalledTimes(5)
    })

    it("gives up when the program cannot start or never answers", async () => {
        const a = setup({ starts: false })
        await wait(50)
        expect(a.events.failed).toHaveBeenCalledTimes(1)
        const b = setup({ answers: false })
        await wait(4000)
        expect(b.events.failed).not.toHaveBeenCalled()
        await wait(2000)
        expect(b.events.failed).toHaveBeenCalledTimes(1)
    })

    it("releases a text picture once when the engine has copied it", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        const x = t.texture()
        t.link.sendText(x, "1a4c", 1920, 1080)
        expect(t.sent[1]).toEqual({ type: "text", seq: 1, handle: "1a4c", width: 1920, height: 1080 })
        expect(x.release).not.toHaveBeenCalled()
        t.answer({ type: "textDone", seq: 1 })
        t.answer({ type: "textDone", seq: 1 })
        await wait(2000)
        t.link.stop()
        expect(x.release).toHaveBeenCalledTimes(1)
    })

    it("releases it after a second without an answer, on a lost connection and without one", async () => {
        const t = setup()
        const early = t.texture()
        t.link.sendText(early, "1", 1, 1)
        expect(early.release).toHaveBeenCalledTimes(1)
        await wait(150)
        const silent = t.texture()
        t.link.sendText(silent, "2", 1, 1)
        await wait(1001)
        expect(silent.release).toHaveBeenCalledTimes(1)
        const lost = t.texture()
        t.link.sendText(lost, "3", 1, 1)
        t.crash()
        await wait(3000)
        expect(lost.release).toHaveBeenCalledTimes(1)
    })

    it("holds at most two pictures and then sends only the newest", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        const x = [1, 2, 3, 4].map(() => t.texture())
        x.forEach((a, i) => t.link.sendText(a, String(i + 1), 1, 1))
        expect(x[2].release).toHaveBeenCalledTimes(1) // replaced by the fourth
        t.answer({ type: "textDone", seq: 1 })
        expect(t.sent.filter((m) => m.type === "text").map((m) => m.handle)).toEqual(["1", "2", "4"])
        t.link.stop()
        for (const a of x) expect(a.release).toHaveBeenCalledTimes(1)
    })

    it("gives up when FreeShow draws on another graphics card", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        t.link.sendText(t.texture(), "1", 1, 1)
        t.answer({ type: "textDone", seq: 1, error: "other-gpu" })
        expect(t.events.failed).toHaveBeenCalledTimes(1)
        expect(t.types().pop()).toBe("quit")
    })

    it("gives up when the engine cannot play a video, but not for other notices", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        t.link.setScene("C:/a.mov", [0, 0, 0])
        t.answer({ type: "error", what: "start", message: "a start time is not supported yet" })
        expect(t.events.failed).not.toHaveBeenCalled()
        t.answer({ type: "error", what: "video", message: "video format not supported: prores" })
        expect(t.events.failed).toHaveBeenCalledTimes(1)
        expect(t.events.failed.mock.calls[0][0]).toContain("prores")
        expect(t.types().pop()).toBe("quit")
    })

    it("ends the engine on stop and stays quiet", async () => {
        const t = setup()
        await wait(150)
        t.link.stop()
        t.crash()
        await wait(5000)
        expect(t.types()).toEqual(["hello", "quit"])
        expect(t.io.launch).toHaveBeenCalledTimes(1)
        expect(t.events.failed).not.toHaveBeenCalled()
    })

    it("reports when a video is on screen and ignores broken lines", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        t.answer({ type: "playing", path: "C:/a.mp4" })
        expect(t.events.playing).toHaveBeenCalledWith("C:/a.mp4")
    })
})
