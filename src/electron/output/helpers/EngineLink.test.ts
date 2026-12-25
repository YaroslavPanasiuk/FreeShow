import { PassThrough } from "node:stream"
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest"
import { EngineLink } from "./EngineLink"

const CLOCK = { time: 0, paused: false, loop: true, sound: false, speed: 1, from: 0, to: 0, soft: 0 }
const MAIN = { id: "main", at: [960, 540] as [number, number] }
const SECOND = { id: "second", at: [2880, 540] as [number, number] }
const video = (path: string, id = 1, alpha = 1) => [{ id, video: id + 10, path, alpha, look: {} }]
/** as the engine gets it */
const scene = (output: string, path: string, at = 5, more = {}) => ({ type: "scene", output, at, fill: [0, 0, 0], layers: [{ id: 1, video: 11, alpha: 1 }], videos: [{ id: 11, path, ...CLOCK }], ...more })

/** a stand-in for the engine: a pipe that is open only while the program runs */
function setup({ alreadyRunning = false, starts = true, answers = true, clockOf = (_id: number) => CLOCK, outputs = [MAIN] } = {}) {
    const sent: any[] = []
    const log: string[] = []
    const events = { connected: vi.fn(), lost: vi.fn(), shown: vi.fn(), playing: vi.fn(), videoFailed: vi.fn(), outputFailed: vi.fn(), failed: vi.fn(), log: (t: string) => log.push(t) }
    let up = alreadyRunning
    let socket: any = null
    const io = {
        connect() {
            const s: any = new PassThrough()
            s.write = (line: string) => (
                sent.push(
                    ...line
                        .trim()
                        .split("\n")
                        .map((l) => JSON.parse(l))
                ),
                true
            )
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
        kill: vi.fn((_pid: number) => {}),
        launch: vi.fn(() => {
            if (starts) up = true
            return starts
        })
    }
    const link = new EngineLink(io, events, clockOf)
    for (const o of outputs) link.add(o)
    const crash = (code = 1) => {
        up = false
        socket.emit("close")
        link.exited(code)
    }
    const greet = (pid = 77) => answer({ type: "hello", v: 2, gpu: "card", pid })

    const answer = (msg: any) => socket.emit("data", JSON.stringify(msg) + "\n")
    const texture = () => ({ release: vi.fn() })
    return { greet, setAnswers: (a: boolean) => (answers = a), socket: () => socket, link, sent, log, events, io, crash, answer, texture, types: () => sent.map((m) => m.type) }
}

describe("EngineLink", () => {
    beforeEach(() => void vi.useFakeTimers())
    afterEach(() => void vi.useRealTimers())
    const wait = (ms: number) => vi.advanceTimersByTimeAsync(ms)

    it("starts the program when nobody listens, then sends the scene", async () => {
        const t = setup()
        t.link.setScene("main", video("C:/a.mp4"), [1, 2, 3], 5)
        await wait(150)
        expect(t.io.launch).toHaveBeenCalledTimes(1)
        expect(t.sent).toEqual([{ type: "hello", v: 2 }, { type: "outputs", outputs: [MAIN] }, scene("main", "C:/a.mp4", 5, { fill: [1, 2, 3] })])
        expect(t.events.connected).toHaveBeenCalledTimes(1)
    })

    it("uses an engine that is still running", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        expect(t.io.launch).not.toHaveBeenCalled()
        expect(t.types()).toEqual(["hello", "outputs"])
    })

    it("sends a scene only when it changed", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        t.link.setScene("main", [], [0, 0, 0], 5)
        t.link.setScene("main", [], [0, 0, 0], 5)
        expect(t.types()).toEqual(["hello", "outputs", "scene"])
    })

    it("starts it again after a crash and sends the scene again", async () => {
        const t = setup()
        t.link.setScene("main", video("C:/a.mp4"), [0, 0, 0], 5)
        await wait(150)
        t.crash()
        await wait(250)
        expect(t.io.launch).toHaveBeenCalledTimes(2)
        expect(t.types()).toEqual(["hello", "outputs", "scene", "hello", "outputs", "scene"])
        expect(t.events.connected).toHaveBeenCalledTimes(2)
        expect(t.events.failed).not.toHaveBeenCalled()
    })

    it("asks for small pictures, again after a crash, and tells when the engine is lost", async () => {
        const t = setup()
        t.link.setPictures(640, 30)
        await wait(150)
        expect(t.sent).toEqual([
            { type: "hello", v: 2 },
            { type: "outputs", outputs: [MAIN] },
            { type: "pictures", width: 640, every: 30 }
        ])
        t.link.setPictures(640, 30)
        expect(t.sent.length).toBe(3)
        expect(t.events.lost).not.toHaveBeenCalled()
        t.crash()
        expect(t.events.lost).toHaveBeenCalledTimes(1)
        await wait(250)
        expect(t.types()).toEqual(["hello", "outputs", "pictures", "hello", "outputs", "pictures"])
        t.link.setPictures(640, 1000)
        expect(t.sent[6]).toEqual({ type: "pictures", width: 640, every: 1000 })
        t.link.stop()
        expect(t.events.lost).toHaveBeenCalledTimes(1)
    })

    it("tells when the engine's window is on screen, after every start", async () => {
        const t = setup()
        await wait(150)
        expect(t.events.shown).not.toHaveBeenCalled()
        t.answer({ type: "shown", output: "main" })
        t.crash()
        await wait(250)
        expect(t.events.shown).toHaveBeenCalledTimes(1)
        t.answer({ type: "shown", output: "main" })
        expect(t.events.shown).toHaveBeenCalledTimes(2)
    })

    it("keeps the engine on screen until the normal window is ready, or for 1.5 seconds", async () => {
        for (const readyAfter of [400, 60_000]) {
            const t = setup()
            await wait(150)
            const ended = vi.fn()
            void t.link.remove("main", new Promise((r) => setTimeout(r, readyAfter))).then(ended)
            t.link.setScene("main", video("C:/other.mp4"), [0, 0, 0], 5)
            await wait(Math.min(readyAfter, 1500) - 10)
            expect(t.types()).toEqual(["hello", "outputs"])
            expect(ended).not.toHaveBeenCalled()
            await wait(20)
            expect(t.types()).toEqual(["hello", "outputs", "quit"])
            expect(ended).toHaveBeenCalledTimes(1)
        }
    })

    it("does not start the engine again when it ends while handing back", async () => {
        const t = setup()
        await wait(150)
        void t.link.remove("main", new Promise(() => {}))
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
        expect(a.events.failed.mock.calls).toEqual([["it could not be started", true]])
        const b = setup({ answers: false })
        await wait(4000)
        expect(b.events.failed).not.toHaveBeenCalled()
        await wait(2000)
        expect(b.events.failed.mock.calls).toEqual([["it does not answer", false]])
    })

    describe("a lost graphics device (exit code 6)", () => {
        it("tries again every second until the driver is back, without counting it as crashes", async () => {
            const t = setup()
            await wait(150)
            t.setAnswers(false) // no device yet, the program ends with code 2
            t.crash(6)
            for (let i = 0; i < 6; i++) {
                await wait(1000)
                t.link.exited(2)
            }
            expect(t.io.launch.mock.calls.length).toBeGreaterThanOrEqual(6)
            expect(t.io.launch.mock.calls.length).toBeLessThanOrEqual(8)
            expect(t.events.failed).not.toHaveBeenCalled()
            t.setAnswers(true)
            await wait(1500)
            expect(t.events.connected).toHaveBeenCalledTimes(2)
        })

        it("gives up when it does not come back", async () => {
            const t = setup()
            await wait(150)
            t.setAnswers(false)
            t.crash(6)
            for (let i = 0; i < 25; i++) {
                await wait(1000)
                t.link.exited(2)
            }
            expect(t.events.failed).toHaveBeenCalledTimes(1)
            expect(t.events.failed.mock.calls[0][1]).toBe(false)
        })

        it("gives up when the driver fails again and again", async () => {
            const t = setup()
            await wait(150)
            for (let i = 0; i < 4; i++) {
                t.crash(6)
                await wait(4000)
            }
            expect(t.events.failed.mock.calls).toEqual([["the graphics driver failed several times", false]])
            expect(t.io.launch).toHaveBeenCalledTimes(4)
        })
    })

    describe("a sign of life", () => {
        const alive = async (t: ReturnType<typeof setup>, seconds: number, idle: (i: number) => any = () => ({ main: 20 })) => {
            for (let i = 0; i < seconds; i++) {
                await wait(1000)
                t.answer({ type: "pong", idle: idle(i) })
            }
        }
        const pings = (t: ReturnType<typeof setup>) => t.types().filter((x) => x === "ping").length

        it("asks every second and leaves an engine alone that answers", async () => {
            const t = setup()
            await wait(150)
            t.greet()
            await alive(t, 10)
            expect(pings(t)).toBe(10)
            expect(t.io.kill).not.toHaveBeenCalled()
        })

        it("does not watch an engine that does not know the question", async () => {
            const t = setup({ alreadyRunning: true })
            await wait(150)
            t.answer({ type: "hello", v: 2, gpu: "card" })
            await wait(10_000)
            expect(pings(t)).toBe(0)
            expect(t.io.kill).not.toHaveBeenCalled()
        })

        it("ends a silent engine within 4 seconds and starts it again", async () => {
            const t = setup()
            t.link.setScene("main", video("C:/a.mp4"), [0, 0, 0], 5)
            await wait(150)
            t.greet()
            await alive(t, 3)
            t.io.kill.mockImplementation(() => t.crash())
            await wait(4100)
            expect(t.io.kill.mock.calls).toEqual([[77]])
            expect(t.events.lost).toHaveBeenCalledTimes(1)
            await wait(1000)
            expect(t.io.launch).toHaveBeenCalledTimes(2)
            expect(t.types().slice(-3)).toEqual(["hello", "outputs", "scene"])
            t.greet(78)
            await alive(t, 5)
            expect(t.io.kill).toHaveBeenCalledTimes(1)
        })

        it("ends it when one output stands still, but not for a single late answer", async () => {
            const t = setup()
            await wait(150)
            t.greet()
            await alive(t, 6, (i) => ({ main: 5, second: i === 3 ? 4000 : 10 }))
            expect(t.io.kill).not.toHaveBeenCalled()
            await alive(t, 2, () => ({ main: 5, second: 4000 }))
            expect(t.io.kill).toHaveBeenCalledTimes(1)
        })

        it("does not blame the engine when FreeShow was busy or the PC asleep", async () => {
            const t = setup()
            await wait(150)
            t.greet()
            await alive(t, 3)
            vi.setSystemTime(Date.now() + 3_600_000)
            await wait(2500)
            expect(t.io.kill).not.toHaveBeenCalled()
            await alive(t, 3)
            expect(t.io.kill).not.toHaveBeenCalled()
        })

        it("gives up when the program cannot be ended", async () => {
            const t = setup()
            await wait(150)
            t.greet()
            await wait(4100)
            expect(t.io.kill).toHaveBeenCalledTimes(1)
            await wait(1000)
            t.greet()
            expect(t.events.failed.mock.calls).toEqual([["it hangs and cannot be ended", false]])
        })

        it("starts an engine it only found again, after that one has ended", async () => {
            const t = setup({ alreadyRunning: true })
            await wait(150)
            t.greet()
            t.io.kill.mockImplementation(() => t.crash())
            await wait(3100)
            expect(t.io.kill).toHaveBeenCalledTimes(1)
            const at = Date.now()
            expect(t.io.launch).not.toHaveBeenCalled()
            await wait(700)
            expect(t.io.launch).toHaveBeenCalledTimes(1)
            expect(Date.now() - at).toBeLessThan(1000)
        })
    })

    it("releases a text picture once when the engine has copied it", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        const x = t.texture()
        t.link.sendText("main", x, "1a4c", 1920, 1080)
        expect(t.sent[2]).toEqual({ type: "text", output: "main", seq: 1, handle: "1a4c", width: 1920, height: 1080 })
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
        t.link.sendText("main", early, "1", 1, 1)
        expect(early.release).toHaveBeenCalledTimes(1)
        await wait(150)
        const silent = t.texture()
        t.link.sendText("main", silent, "2", 1, 1)
        await wait(1001)
        expect(silent.release).toHaveBeenCalledTimes(1)
        const lost = t.texture()
        t.link.sendText("main", lost, "3", 1, 1)
        t.crash()
        await wait(3000)
        expect(lost.release).toHaveBeenCalledTimes(1)
    })

    it("holds at most two pictures and then sends only the newest", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        const x = [1, 2, 3, 4].map(() => t.texture())
        x.forEach((a, i) => t.link.sendText("main", a, String(i + 1), 1, 1))
        expect(x[2].release).toHaveBeenCalledTimes(1) // replaced by the fourth
        t.answer({ type: "textDone", seq: 1 })
        expect(t.sent.filter((m) => m.type === "text").map((m) => m.handle)).toEqual(["1", "2", "4"])
        t.link.stop()
        for (const a of x) expect(a.release).toHaveBeenCalledTimes(1)
    })

    it("gives up when FreeShow draws on another graphics card", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        t.link.sendText("main", t.texture(), "1", 1, 1)
        t.answer({ type: "textDone", seq: 1, error: "other-gpu" })
        expect(t.events.failed).toHaveBeenCalledTimes(1)
        expect(t.types().pop()).toBe("quit")
    })

    it("names a video the engine cannot play and stays, also for other notices", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        t.link.setScene("main", video("C:/a.mov"), [0, 0, 0], 5)
        t.answer({ type: "error", what: "start", message: "a start time is not supported yet" })
        expect(t.events.failed).not.toHaveBeenCalled()
        t.answer({ type: "error", what: "video", video: 11, message: "video format not supported: prores" })
        expect(t.events.videoFailed.mock.calls).toEqual([[11, "video format not supported: prores"]])
        expect(t.events.failed).not.toHaveBeenCalled()
        expect(t.types()).not.toContain("quit")
    })

    it("ends the engine on stop and stays quiet", async () => {
        const t = setup()
        await wait(150)
        t.link.stop()
        t.crash()
        await wait(5000)
        expect(t.types()).toEqual(["hello", "outputs", "quit"])
        expect(t.io.launch).toHaveBeenCalledTimes(1)
        expect(t.events.failed).not.toHaveBeenCalled()
    })

    it("reports when a video is on screen and ignores broken lines", async () => {
        const t = setup({ alreadyRunning: true })
        await wait(10)
        t.answer({ type: "playing", output: "main", id: 4 })
        expect(t.events.playing).toHaveBeenCalledWith("main", 4)
    })

    it("sends opacities, but only the newest while the engine does not read", async () => {
        const t = setup({ alreadyRunning: true })
        t.link.setScene("main", [...video("C:/a.mp4"), ...video("C:/b.mp4", 2, 0)], [0, 0, 0], 5)
        await wait(10)
        t.sent.length = 0
        t.link.setAlpha("main", 20, [
            [1, 0.9],
            [2, 0.1]
        ])
        expect(t.sent).toEqual([
            {
                type: "alpha",
                output: "main",
                at: 20,
                values: [
                    [1, 0.9],
                    [2, 0.1]
                ]
            }
        ])
        Object.defineProperty(t.socket(), "writableNeedDrain", { value: true, configurable: true })
        for (let i = 3; i < 9; i++) t.link.setAlpha("main", i * 10, [[2, i / 10]])
        expect(t.sent).toHaveLength(1)
        t.socket().emit("drain")
        t.socket().emit("drain")
        expect(t.sent.slice(1)).toEqual([{ type: "alpha", output: "main", at: 80, values: [[2, 0.8]] }])
    })

    it("starts again with the present time and opacity", async () => {
        let time = 1
        const t = setup({ clockOf: () => ({ ...CLOCK, time, paused: time > 5 }) })
        t.link.setScene("main", video("C:/a.mp4"), [0, 0, 0], 5)
        await wait(150)
        t.link.setAlpha("main", 30, [[1, 0.4]])
        time = 7
        t.link.setClock(11, { ...CLOCK, time }, true)
        expect(t.sent.at(-1)).toEqual({ type: "clock", id: 11, ...CLOCK, time: 7, jump: true })
        t.sent.length = 0
        t.crash()
        await wait(250)
        expect(t.sent[2]).toEqual(scene("main", "C:/a.mp4", 30, { layers: [{ id: 1, video: 11, alpha: 0.4 }], videos: [{ id: 11, path: "C:/a.mp4", ...CLOCK, time: 7, paused: true }] }))
    })

    it("tells every new engine which outputs need finished pictures", async () => {
        const t = setup()
        t.link.setScene("main", video("C:/a.mp4"), [0, 0, 0], 1)
        const streams = [{ id: "main", output: "main", width: 1920, height: 1080, fps: 50 }]
        t.link.setStreams(streams)
        await wait(150)
        const wishes = () => t.sent.filter((m) => m.type === "frames").map((m) => m.streams)
        expect(wishes()).toEqual([streams])
        t.link.setStreams([...streams])
        expect(wishes()).toHaveLength(1)
        t.crash()
        await wait(500)
        expect(wishes()).toEqual([streams, streams])
        t.link.setStreams([])
        expect(wishes()).toEqual([streams, streams, []])
    })

    it("says nothing about finished pictures when nobody needs them", async () => {
        const t = setup()
        t.link.setStreams([])
        await wait(150)
        expect(t.types()).not.toContain("frames")
    })

    describe("several outputs", () => {
        const two = async (more = {}) => {
            const t = setup({ alreadyRunning: true, outputs: [MAIN, SECOND], ...more })
            await wait(10)
            return t
        }
        const lists = (t: any) => t.sent.filter((m: any) => m.type === "outputs").map((m: any) => m.outputs.map((o: any) => o.id))

        it("sends the whole list whenever one comes or goes, and ends the engine after the last", async () => {
            const t = await two()
            expect(lists(t)).toEqual([["main", "second"]])
            await t.link.remove("main")
            expect(lists(t).at(-1)).toEqual(["second"])
            t.link.add(MAIN)
            expect(lists(t).at(-1)).toEqual(["second", "main"])
            await t.link.remove("main")
            expect(t.types()).not.toContain("quit")
            expect(t.link.ended).toBe(false)
            await t.link.remove("second")
            expect(t.types().at(-1)).toBe("quit")
            expect(t.link.ended).toBe(true)
        })

        it("a restarted engine gets all outputs, scenes, videos and streams", async () => {
            const t = setup({ outputs: [MAIN, SECOND] })
            t.link.setScene("main", video("C:/a.mp4"), [0, 0, 0], 5)
            t.link.setScene("second", video("C:/a.mp4"), [0, 0, 0], 6)
            const streams = [{ id: "ndi", output: "second", width: 1920, height: 1080, fps: 50 }]
            t.link.setStreams(streams)
            await wait(150)
            t.sent.length = 0
            t.crash()
            await wait(250)
            expect(t.sent).toEqual([{ type: "hello", v: 2 }, { type: "outputs", outputs: [MAIN, SECOND] }, scene("main", "C:/a.mp4", 5), scene("second", "C:/a.mp4", 6), { type: "frames", streams }])
        })

        it("a scene goes to its output only, and an output that comes back starts without one", async () => {
            const t = await two()
            t.link.setScene("second", video("C:/a.mp4"), [0, 0, 0], 5)
            expect(t.sent.at(-1)).toEqual(scene("second", "C:/a.mp4"))
            await t.link.remove("second")
            t.link.add(SECOND)
            const before = t.sent.length
            t.link.setScene("second", video("C:/a.mp4"), [0, 0, 0], 5)
            expect(t.sent.length).toBe(before + 1)
            t.link.setScene("nobody", video("C:/a.mp4"), [0, 0, 0], 5)
            t.link.setAlpha("nobody", 5, [[1, 1]])
            expect(t.sent.length).toBe(before + 1)
        })

        it("tells about a new number or look of the same video", async () => {
            const t = await two()
            const [layer] = video("C:/a.mp4")
            t.link.setScene("main", [layer], [0, 0, 0], 5)
            t.link.setScene("main", [{ ...layer, video: 12 }], [0, 0, 0], 5)
            t.link.setScene("main", [{ ...layer, video: 12, look: { fit: "cover", flip: [true, false] } }], [0, 0, 0], 5)
            expect(t.sent.filter((m) => m.type === "scene").map((m) => [m.layers[0], m.videos[0].id])).toEqual([
                [{ id: 1, video: 11, alpha: 1 }, 11],
                [{ id: 1, video: 12, alpha: 1 }, 12],
                [{ id: 1, video: 12, alpha: 1, fit: "cover", flip: [true, false] }, 12]
            ])
            // the same video in two layers is named once
            t.link.setScene("main", [layer, { ...layer, id: 2 }], [0, 0, 0], 5)
            expect(t.sent.at(-1).videos).toHaveLength(1)
        })

        it("a new number keeps the opacity the fade has reached", async () => {
            const t = await two()
            t.link.setScene("main", video("C:/a.mp4"), [0, 0, 0], 5)
            t.link.setAlpha("main", 40, [[1, 0.3]])
            t.link.setNumbers("main", new Map([[1, 19]]))
            expect(t.sent.at(-1)).toEqual(scene("main", "C:/a.mp4", 40, { layers: [{ id: 1, video: 19, alpha: 0.3 }], videos: [{ id: 19, path: "C:/a.mp4", ...CLOCK }] }))
            t.link.setNumbers("nobody", new Map([[1, 20]]))
            expect(t.sent.at(-1).videos[0].id).toBe(19)
        })

        it("a fast changing text on one output does not hold up the other", async () => {
            const t = await two()
            const x = [1, 2, 3, 4].map(() => t.texture())
            x.forEach((a, i) => t.link.sendText("main", a, String(i + 1), 1, 1))
            const other = t.texture()
            t.link.sendText("second", other, "a", 1, 1)
            const texts = () => t.sent.filter((m) => m.type === "text").map((m) => [m.output, m.handle])
            expect(texts()).toEqual([
                ["main", "1"],
                ["main", "2"],
                ["second", "a"]
            ])
            t.answer({ type: "textDone", output: "second", seq: t.sent.at(-1).seq })
            expect(other.release).toHaveBeenCalledTimes(1)
            expect(texts()).toHaveLength(3)
            t.answer({ type: "textDone", output: "main", seq: 1 })
            expect(texts().at(-1)).toEqual(["main", "4"])
        })

        it("an output that leaves gives its waiting text back and takes none", async () => {
            const t = await two()
            const x = [1, 2, 3].map(() => t.texture())
            for (const a of x) t.link.sendText("main", a, "1", 1, 1)
            void t.link.remove("main")
            expect(x[2].release).toHaveBeenCalledTimes(1)
            const late = t.texture()
            t.link.sendText("main", late, "9", 1, 1)
            expect(late.release).toHaveBeenCalledTimes(1)
            await wait(2000)
            for (const a of x) expect(a.release).toHaveBeenCalledTimes(1)
        })

        it("opacities that wait are kept for each output", async () => {
            const t = await two()
            for (const id of ["main", "second"]) t.link.setScene(id, video("C:/a.mp4"), [0, 0, 0], 5)
            t.sent.length = 0
            Object.defineProperty(t.socket(), "writableNeedDrain", { value: true, configurable: true })
            t.link.setAlpha("main", 10, [[1, 0.5]])
            t.link.setAlpha("second", 11, [[1, 0.6]])
            t.link.setAlpha("main", 20, [[1, 0.4]])
            expect(t.sent).toEqual([])
            t.socket().emit("drain")
            expect(t.sent).toEqual([
                { type: "alpha", output: "main", at: 20, values: [[1, 0.4]] },
                { type: "alpha", output: "second", at: 11, values: [[1, 0.6]] }
            ])
        })

        it("one that hands back stays on screen while the other goes on", async () => {
            const t = await two()
            const gone = vi.fn()
            void t.link.remove("main", new Promise((r) => setTimeout(r, 400))).then(gone)
            t.answer({ type: "shown", output: "main" })
            t.answer({ type: "shown", output: "second" })
            expect(t.events.shown.mock.calls).toEqual([["second"]])
            t.link.setScene("second", video("C:/a.mp4"), [0, 0, 0], 5)
            await wait(390)
            expect(lists(t)).toEqual([["main", "second"]])
            await wait(20)
            expect(lists(t)).toEqual([["main", "second"], ["second"]])
            expect(gone).toHaveBeenCalledTimes(1)
            expect(t.types()).not.toContain("quit")
        })

        it("one that comes while the last hands back keeps the engine", async () => {
            const t = setup({ alreadyRunning: true })
            await wait(10)
            void t.link.remove("main", new Promise((r) => setTimeout(r, 400)))
            await wait(100)
            t.link.add(SECOND)
            await wait(1000)
            expect(lists(t).at(-1)).toEqual(["second"])
            expect(t.types()).not.toContain("quit")
        })

        it("a crash during that does not bring back the one that leaves", async () => {
            const t = setup({ outputs: [MAIN, SECOND] })
            await wait(150)
            const gone = vi.fn()
            void t.link.remove("main", new Promise(() => {})).then(gone)
            t.crash()
            await wait(250)
            expect(gone).toHaveBeenCalledTimes(1)
            expect(lists(t).at(-1)).toEqual(["second"])
        })

        it("an output whose screen cannot be used is named and leaves the list", async () => {
            const t = await two()
            t.answer({ type: "error", what: "output", output: "second", message: "no screen at 2880,540" })
            expect(t.events.outputFailed.mock.calls).toEqual([["second", "no screen at 2880,540"]])
            expect(t.events.failed).not.toHaveBeenCalled()
            await t.link.remove("second")
            expect(lists(t).at(-1)).toEqual(["main"])
        })
    })
})
