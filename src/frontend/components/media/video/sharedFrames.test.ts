import { afterEach, beforeEach, describe, expect, it, vi } from "vitest"
import { MAX_SHARED_WIDTH, sharedFrameSize, sharedPictureWidth, type FramePort } from "./sharedFrames"
import { SharedFramesClient } from "./sharedFramesClient"
import { SharedFramesSource } from "./sharedFramesSource"

type FakePort = FramePort & { sent: any[]; closed: boolean; receive: (data: any) => void }
function fakePort(): FakePort {
    const port: FakePort = {
        sent: [],
        closed: false,
        onmessage: null,
        postMessage: (m) => port.sent.push(m),
        close: () => (port.closed = true),
        receive: (data) => port.onmessage?.({ data } as MessageEvent)
    }
    return port
}

beforeEach(() => vi.useFakeTimers())
afterEach(() => vi.useRealTimers())

describe("sharedFrameSize", () => {
    it("keeps the video's aspect ratio at the asked width", () => {
        expect(sharedFrameSize(3840, 2160, 320)).toEqual({ width: 320, height: 180 })
        expect(sharedFrameSize(1080, 1920, 90)).toEqual({ width: 90, height: 160 })
    })
    it("never exceeds the video or the limit", () => {
        expect(sharedFrameSize(640, 360, 900)).toEqual({ width: 640, height: 360 })
        expect(sharedFrameSize(3840, 2160, 3000)).toEqual({ width: MAX_SHARED_WIDTH, height: (MAX_SHARED_WIDTH * 9) / 16 })
    })
    it("is unknown until the video has a size", () => expect(sharedFrameSize(0, 0, 320)).toBeNull())
})

describe("sharedPictureWidth", () => {
    it("follows the size on screen in steps, so small layout changes ask for nothing new", () => {
        expect(sharedPictureWidth(301, false)).toBe(304)
        expect(sharedPictureWidth(304, true)).toBe(304)
    })
    it("lets a large preview play the file, and scales up for a large stage display", () => {
        expect(sharedPictureWidth(1920, false)).toBe(0)
        expect(sharedPictureWidth(1920, true)).toBe(MAX_SHARED_WIDTH)
    })
    it("is unknown until it is laid out", () => expect([sharedPictureWidth(0, false), sharedPictureWidth(0, true)]).toEqual([0, 0]))
})

describe("SharedFramesClient (preview)", () => {
    const frame = (path: string) => ({ type: "frame", path, width: 2, height: 2, data: new ArrayBuffer(16) })
    function setup() {
        const request = vi.fn()
        const client = new SharedFramesClient(request)
        const modes: string[] = []
        const frames: any[] = []
        const stop = client.subscribe("out", "a.mp4", 300, { onMode: (m) => modes.push(m), onFrame: (f) => frames.push(f) })
        return { client, request, modes, frames, stop }
    }

    it("passes on how the engine's pictures are to be read", () => {
        const { client, frames } = setup()
        const port = fakePort()
        client.setPort("out", "engine", port)
        port.receive({ ...frame("a.mp4"), nv12: true })
        port.receive(frame("a.mp4"))
        expect(frames.map((f) => f.nv12)).toEqual([true, undefined])
    })

    it("asks for a link, then for the file, and shows the pictures", () => {
        const { client, request, modes, frames } = setup()
        expect(request).toHaveBeenCalledWith("out")
        const port = fakePort()
        client.setPort("out", "w1", port)
        expect(port.sent).toEqual([{ type: "want", path: "a.mp4", width: 300 }])
        port.receive(frame("a.mp4"))
        expect(modes).toEqual(["shared"])
        expect(frames).toHaveLength(1)
        expect(port.sent[1]).toEqual({ type: "ack", path: "a.mp4" })
    })
    it("plays the file itself at once when no output is available", () => {
        const { client, modes } = setup()
        client.setPort("out", "", null)
        expect(modes).toEqual(["own"])
    })
    it("goes back to the file at once when the output is hidden, and shares again when it is shown", () => {
        const { client, request, modes } = setup()
        client.setPort("out", "w1", fakePort())
        const port = fakePort()
        client.setPort("out", "w1", port)
        port.receive(frame("a.mp4"))
        client.setPort("out", "w1", null)
        expect(port.closed).toBe(true)
        expect(modes).toEqual(["shared", "own"])
        request.mockClear()
        vi.advanceTimersByTime(3500)
        expect(request).toHaveBeenCalledTimes(1)
        const shown = fakePort()
        client.setPort("out", "w1", shown)
        shown.receive(frame("a.mp4"))
        expect(modes).toEqual(["shared", "own", "shared"])
    })
    it("does not wait for the next file either while no output is available", () => {
        const { client } = setup()
        client.setPort("out", "", null)
        const modes: string[] = []
        client.subscribe("out", "b.mp4", 300, { onMode: (m) => modes.push(m), onFrame: () => {} })
        expect(modes).toEqual(["own"])
    })
    it("plays the file itself when no picture comes in time, and switches when one does", () => {
        const { client, modes } = setup()
        const port = fakePort()
        client.setPort("out", "w1", port)
        vi.advanceTimersByTime(1000)
        expect(modes).toEqual(["own"])
        port.receive(frame("a.mp4"))
        expect(modes).toEqual(["own", "shared"])
    })
    it("keeps the picture of a paused video", () => {
        const { client, modes } = setup()
        const port = fakePort()
        client.setPort("out", "w1", port)
        port.receive(frame("a.mp4"))
        for (let i = 0; i < 20; i++) {
            vi.advanceTimersByTime(500)
            port.receive({ type: "alive", path: "a.mp4" })
        }
        expect(modes).toEqual(["shared"])
    })
    it("goes back to the file when the output falls silent, and reconnects", () => {
        const { client, request, modes } = setup()
        const port = fakePort()
        client.setPort("out", "w1", port)
        port.receive(frame("a.mp4"))
        vi.advanceTimersByTime(2600)
        expect(modes).toEqual(["shared", "own"])
        vi.advanceTimersByTime(3500)
        expect(request.mock.calls.length).toBeGreaterThan(1)
        const next = fakePort()
        client.setPort("out", "w1", next)
        expect(port.closed).toBe(true)
        expect(next.sent).toEqual([{ type: "want", path: "a.mp4", width: 300 }])
        next.receive(frame("a.mp4"))
        expect(modes).toEqual(["shared", "own", "shared"])
    })
    it("never shows a picture of another file", () => {
        const { client, frames, modes } = setup()
        const port = fakePort()
        client.setPort("out", "w1", port)
        port.receive(frame("b.mp4"))
        expect(frames).toHaveLength(0)
        expect(modes).toEqual([])
    })
    it("serves two previews of one file with one request at the larger width", () => {
        const { client, frames, stop } = setup()
        const port = fakePort()
        client.setPort("out", "w1", port)
        const more: any[] = []
        const stop2 = client.subscribe("out", "a.mp4", 500, { onMode: () => {}, onFrame: (f) => more.push(f) })
        expect(port.sent[1]).toEqual({ type: "want", path: "a.mp4", width: 500 })
        port.receive(frame("a.mp4"))
        expect([frames.length, more.length]).toEqual([1, 1])
        expect(port.sent.filter((m) => m.type === "ack")).toHaveLength(1)
        stop2()
        expect(port.sent[port.sent.length - 1]).toEqual({ type: "want", path: "a.mp4", width: 300 })
        stop()
        expect(port.sent[port.sent.length - 1]).toEqual({ type: "stop", path: "a.mp4" })
    })
    it("closes the link and stops asking after the last preview is gone", () => {
        const { client, request, stop } = setup()
        const port = fakePort()
        client.setPort("out", "w1", port)
        stop()
        expect(port.closed).toBe(true)
        vi.advanceTimersByTime(20000)
        expect(request).toHaveBeenCalledTimes(1)
        const late = fakePort()
        client.setPort("out", "w1", late)
        expect(late.closed).toBe(true)
    })
    describe("with several windows playing the output's files (captured output)", () => {
        function setup2() {
            const s = setup()
            const [first, second] = [fakePort(), fakePort()]
            s.client.setPort("out", "w1", first)
            return { ...s, first, second }
        }
        it("asks a window that appears later too, and takes the pictures from the one that has them", () => {
            const { client, modes, frames, first, second } = setup2()
            vi.advanceTimersByTime(600)
            client.setPort("out", "w2", second)
            expect(first.closed).toBe(false)
            expect(second.sent).toEqual([{ type: "want", path: "a.mp4", width: 300 }])
            second.receive(frame("a.mp4"))
            expect(modes).toEqual(["own", "shared"])
            expect(frames).toHaveLength(1)
            expect(second.sent[1]).toEqual({ type: "ack", path: "a.mp4" })
            expect(first.sent).toHaveLength(1)
        })
        it("shows only the newest window's pictures while both play the file", () => {
            const { client, frames, first, second } = setup2()
            first.receive(frame("a.mp4"))
            client.setPort("out", "w2", second)
            first.receive(frame("a.mp4"))
            expect(frames).toHaveLength(2)
            second.receive(frame("a.mp4"))
            first.receive(frame("a.mp4"))
            expect(frames).toHaveLength(3)
            // answered all the same, or it would count as not keeping up
            expect(first.sent.filter((m) => m.type === "ack")).toHaveLength(3)
        })
        it("takes the older window's pictures again when the newest closes", () => {
            const { client, modes, frames, first, second } = setup2()
            client.setPort("out", "w2", second)
            second.receive(frame("a.mp4"))
            client.setPort("out", "w2", null)
            first.receive(frame("a.mp4"))
            expect(second.closed).toBe(true)
            expect(frames).toHaveLength(2)
            expect(modes).toEqual(["shared"])
        })
        it("plays the file itself once the last window is gone", () => {
            const { client, modes, first, second } = setup2()
            client.setPort("out", "w2", second)
            second.receive(frame("a.mp4"))
            client.setPort("out", "w1", null)
            expect(first.closed).toBe(true)
            expect(modes).toEqual(["shared"])
            client.setPort("out", "w2", null)
            expect(modes).toEqual(["shared", "own"])
        })
        it("ends the request in every window", () => {
            const { client, stop, first, second } = setup2()
            client.setPort("out", "w2", second)
            stop()
            for (const port of [first, second]) {
                expect(port.sent[port.sent.length - 1]).toEqual({ type: "stop", path: "a.mp4" })
                expect(port.closed).toBe(true)
            }
        })
    })
})

describe("SharedFramesSource (output window)", () => {
    function fakeVideo() {
        const callbacks = new Map<number, (now: number) => void>()
        let nextId = 0
        const video: any = {
            videoWidth: 3840,
            videoHeight: 2160,
            readyState: 4,
            paused: false,
            requestVideoFrameCallback: (cb: any) => (callbacks.set(++nextId, cb), nextId),
            cancelVideoFrameCallback: (id: number) => callbacks.delete(id),
            present: () => {
                const due = [...callbacks.values()]
                callbacks.clear()
                for (const cb of due) cb(Date.now())
            }
        }
        return video
    }
    function setup() {
        const sampler = { capture: vi.fn(async (_v: any, width: number, height: number) => new ArrayBuffer(width * height * 4) as ArrayBuffer | null), destroy: vi.fn() }
        const source = new SharedFramesSource(() => sampler)
        const port = fakePort()
        const video = fakeVideo()
        return { sampler, source, port, video }
    }
    const frames = (port: FakePort) => port.sent.filter((m) => m.type === "frame")
    async function play(video: any, count: number, step = 20) {
        for (let i = 0; i < count; i++) {
            await vi.advanceTimersByTimeAsync(step)
            video.present()
            await vi.advanceTimersByTimeAsync(0)
        }
    }

    it("sends nothing until asked, then a picture at once, also for a paused video", async () => {
        const { source, port, video } = setup()
        video.paused = true
        source.register("out", "a.mp4", video)
        source.setPort("preview|out", "out", port)
        await vi.advanceTimersByTimeAsync(1000)
        expect(port.sent).toEqual([])
        port.receive({ type: "want", path: "a.mp4", width: 320 })
        await vi.advanceTimersByTimeAsync(0)
        expect(frames(port)).toHaveLength(1)
        expect(frames(port)[0]).toMatchObject({ path: "a.mp4", width: 320, height: 180 })
        await vi.advanceTimersByTimeAsync(5000)
        expect(port.sent.filter((m) => m.type === "alive").length).toBeGreaterThanOrEqual(9)
    })
    it("starts when the file appears after the request", async () => {
        const { source, port, video } = setup()
        source.setPort("preview|out", "out", port)
        port.receive({ type: "want", path: "a.mp4", width: 320 })
        source.register("out", "a.mp4", video)
        await play(video, 2)
        expect(frames(port).length).toBeGreaterThan(0)
    })
    it("sends every second frame of a 50 fps video", async () => {
        const { source, port, video } = setup()
        source.register("out", "a.mp4", video)
        source.setPort("preview|out", "out", port)
        port.receive({ type: "want", path: "a.mp4", width: 320 })
        await vi.advanceTimersByTimeAsync(0)
        for (let i = 0; i < 50; i++) {
            await play(video, 1)
            port.receive({ type: "ack", path: "a.mp4" })
        }
        expect(frames(port).length).toBeGreaterThanOrEqual(24)
        expect(frames(port).length).toBeLessThanOrEqual(27)
    })
    it("holds back when the preview does not keep up", async () => {
        const { source, port, video } = setup()
        source.register("out", "a.mp4", video)
        source.setPort("preview|out", "out", port)
        port.receive({ type: "want", path: "a.mp4", width: 320 })
        await play(video, 50)
        expect(frames(port)).toHaveLength(2)
    })
    it("falls silent when a playing video is no longer drawn", async () => {
        const { source, port, video } = setup()
        source.register("out", "a.mp4", video)
        source.setPort("preview|out", "out", port)
        port.receive({ type: "want", path: "a.mp4", width: 320 })
        await play(video, 5)
        await vi.advanceTimersByTimeAsync(1500)
        port.sent.length = 0
        await vi.advanceTimersByTimeAsync(5000)
        expect(port.sent).toEqual([])
    })
    it("falls silent when no picture can be read", async () => {
        const { source, port, video, sampler } = setup()
        sampler.capture.mockResolvedValue(null)
        source.register("out", "a.mp4", video)
        source.setPort("preview|out", "out", port)
        port.receive({ type: "want", path: "a.mp4", width: 320 })
        await play(video, 100)
        expect(port.sent).toEqual([])
    })
    it("stops with the request, the video or the link, and frees the sampler", async () => {
        const { source, port, video, sampler } = setup()
        const unregister = source.register("out", "a.mp4", video)
        source.setPort("preview|out", "out", port)
        port.receive({ type: "want", path: "a.mp4", width: 320 })
        await play(video, 2)
        port.receive({ type: "stop", path: "a.mp4" })
        expect(sampler.destroy).toHaveBeenCalledTimes(1)
        port.receive({ type: "want", path: "a.mp4", width: 320 })
        await play(video, 2)
        unregister()
        expect(sampler.destroy).toHaveBeenCalledTimes(2)
        port.sent.length = 0
        await play(video, 10)
        expect(port.sent).toEqual([])
    })
    it("stops when the link is taken away because the output is hidden", async () => {
        const { source, port, video, sampler } = setup()
        source.register("out", "a.mp4", video)
        source.setPort("preview|out", "out", port)
        port.receive({ type: "want", path: "a.mp4", width: 320 })
        await play(video, 2)
        source.setPort("preview|out", "out", null)
        expect(port.closed).toBe(true)
        expect(sampler.destroy).toHaveBeenCalledTimes(1)
        port.sent.length = 0
        await play(video, 10)
        expect(port.sent).toEqual([])
    })
    it("uses the newest element when a file is started again", async () => {
        const { source, port, video, sampler } = setup()
        const unregisterOld = source.register("out", "a.mp4", video)
        source.setPort("preview|out", "out", port)
        port.receive({ type: "want", path: "a.mp4", width: 320 })
        await play(video, 2)
        const newer = fakeVideo()
        source.register("out", "a.mp4", newer)
        unregisterOld()
        port.receive({ type: "ack", path: "a.mp4" })
        sampler.capture.mockClear()
        await play(newer, 3)
        expect(sampler.capture.mock.calls[0][0]).toBe(newer)
    })
    it("serves a preview and a stage display at the same time, each at its own size", async () => {
        const { source, port, video } = setup()
        const stage = fakePort()
        source.register("out", "a.mp4", video)
        source.setPort("preview|out", "out", port)
        source.setPort("stage|out", "out", stage)
        expect(port.closed).toBe(false)
        port.receive({ type: "want", path: "a.mp4", width: 320 })
        stage.receive({ type: "want", path: "a.mp4", width: 960 })
        await vi.advanceTimersByTimeAsync(0)
        expect(frames(port)[0]).toMatchObject({ width: 320, height: 180 })
        expect(frames(stage)[0]).toMatchObject({ width: 960, height: 540 })
    })
    it("keeps the other link when one ends", async () => {
        const { source, port, video, sampler } = setup()
        const stage = fakePort()
        source.register("out", "a.mp4", video)
        source.setPort("preview|out", "out", port)
        source.setPort("stage|out", "out", stage)
        for (const p of [port, stage]) p.receive({ type: "want", path: "a.mp4", width: 320 })
        await vi.advanceTimersByTimeAsync(0)
        source.setPort("stage|out", "out", null)
        expect([port.closed, stage.closed]).toEqual([false, true])
        expect(sampler.destroy).toHaveBeenCalledTimes(1)
        port.sent.length = 0
        port.receive({ type: "ack", path: "a.mp4" })
        await play(video, 3)
        expect(frames(port).length).toBeGreaterThan(0)
    })
    it("moves every link to the newest element", async () => {
        const { source, port, video, sampler } = setup()
        const stage = fakePort()
        source.register("out", "a.mp4", video)
        source.setPort("preview|out", "out", port)
        source.setPort("stage|out", "out", stage)
        for (const p of [port, stage]) p.receive({ type: "want", path: "a.mp4", width: 320 })
        await vi.advanceTimersByTimeAsync(0)
        sampler.capture.mockClear()
        const newer = fakeVideo()
        source.register("out", "a.mp4", newer)
        await vi.advanceTimersByTimeAsync(0)
        expect(sampler.capture.mock.calls.map((c) => c[0])).toEqual([newer, newer])
    })
})
