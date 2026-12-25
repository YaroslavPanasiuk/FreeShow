import { describe, expect, it } from "vitest"
import { EngineVideos } from "./EngineVideos"

const A = "C:/a.mp4"
const state = (currentTime: number, at: number, more = {}) => ({ currentTime, at, duration: 8, paused: false, loop: true, muted: true, type: "background", ...more })
const on = (outputId: string, s: any, path = A) => ({ [`${path}_${outputId}`]: s })
const LAYER = [{ id: 1, path: A }]
const PLAIN = { speed: 1, from: 0, to: 0, soft: 0 }

/** FreeShow's states every 100 ms; returns the messages other than "keep" */
function run(videos: EngineVideos, from: number, count: number, time: (i: number) => number, more = {}) {
    const said: any[] = []
    for (let i = 0; i < count; i++) said.push(...videos.update(on("main", state(time(i), from + i * 100, more)), from + i * 100 + 2).news)
    return said.filter((m) => m.send !== "keep")
}

describe("EngineVideos, one output", () => {
    const start = (more = {}, at = 1000) => {
        const videos = new EngineVideos()
        videos.update(on("main", state(2, at, more)), at)
        const [layer] = videos.layers("main", LAYER, at + 50)
        return { videos, layer, n: layer.video, clock: videos.now(layer.video, at + 50) }
    }

    it("tells a new video where FreeShow is at this moment", () => {
        expect(start().clock).toEqual({ time: 2.05, paused: false, loop: true, sound: false, ...PLAIN })
        expect(start({ paused: true, loop: false, muted: false }).clock).toEqual({ time: 2, paused: true, loop: false, sound: true, ...PLAIN })
        // close to the end of a loop
        const videos = new EngineVideos()
        videos.update(on("main", state(7.98, 1000)), 1000)
        expect(videos.now(videos.layers("main", LAYER, 1050)[0].video, 1050).time).toBeCloseTo(0.03)
    })

    it("starts where the video is set to start when FreeShow does not play it yet", () => {
        const first = (layer: any) => {
            const videos = new EngineVideos()
            return videos.now(videos.layers("main", [layer], 1000)[0].video, 1000)
        }
        expect(first({ id: 1, path: A, startAt: 12 })).toMatchObject({ time: 12, paused: false, loop: true, sound: false })
        expect(first({ id: 2, path: A, mediaStyle: { fromTime: 3 } })).toMatchObject({ time: 3 })
        expect(first({ id: 3, path: A })).toMatchObject({ time: 0 })
    })

    it("sends nothing while a silent video plays, also when a loop takes a little longer", () => {
        // 8 s of film, 8.06 s of clock
        expect(run(start().videos, 1100, 300, (i) => Math.min(7.99, (2.1 + i * 0.1) % 8.06))).toEqual([])
    })

    it("sends pausing, going on and the loop at once, without a jump", () => {
        const { videos, n } = start()
        expect(run(videos, 1100, 1, () => 2.1, { paused: true })).toEqual([{ id: n, time: 2.1, paused: true, loop: true, sound: false, ...PLAIN, send: "tell" }])
        expect(run(videos, 1200, 100, () => 2.1, { paused: true })).toEqual([])
        expect(run(videos, 11200, 1, () => 2.1)).toMatchObject([{ paused: false, send: "tell" }])
        expect(run(videos, 11300, 1, () => 2.2, { loop: false })).toMatchObject([{ loop: false, send: "tell" }])
    })

    it("sends a jump when the time is not where it should be", () => {
        const { videos } = start()
        expect(run(videos, 1100, 3, (i) => 5 + i * 0.1)).toMatchObject([{ time: 5.002, send: "jump" }])
        expect(run(videos, 1400, 3, (i) => 1 + i * 0.1)).toMatchObject([{ time: 1.002, send: "jump" }])
    })

    describe("with FreeShow's settings", () => {
        const styled = (mediaStyle: any, time = 2, more = {}) => {
            const videos = new EngineVideos()
            videos.update(on("main", state(time, 1000, more)), 1000)
            const n = videos.layers("main", [{ id: 1, path: A, mediaStyle }], 1000)[0].video
            return { videos, n }
        }

        it("tells speed, start, end and soft loop", () => {
            const { videos, n } = styled({ speed: "2", fromTime: 1, toTime: 6, softLoop: 0.5 })
            expect(videos.now(n, 1500)).toEqual({ time: 3, paused: false, loop: true, sound: false, speed: 2, from: 1, to: 6, soft: 0.5 })
        })

        it("sends nothing while a trimmed loop goes round", () => {
            const { videos, n } = styled({ fromTime: 1, toTime: 5 })
            expect(run(videos, 1100, 200, (i) => 1 + ((1.1 + i * 0.1) % 4))).toEqual([])
            expect(videos.now(n, 21_050).time).toBeGreaterThanOrEqual(1)
            expect(videos.now(n, 21_050).time).toBeLessThan(5)
        })

        it("sends nothing while a fast video or a soft loop goes round", () => {
            const fast = styled({ speed: "4" })
            expect(run(fast.videos, 1100, 200, (i) => (2.4 + i * 0.4) % 8)).toEqual([])
            // the first second has been seen when the loop starts again
            const soft = styled({ softLoop: 1 })
            expect(run(soft.videos, 1100, 200, (i) => (2.1 + i * 0.1 < 8 ? 2.1 + i * 0.1 : 1 + ((2.1 + i * 0.1 - 8) % 7)))).toEqual([])
        })

        it("still notices a jump", () => {
            const { videos } = styled({ speed: "2", fromTime: 1, toTime: 7 })
            expect(run(videos, 1100, 5, (i) => 5 + i * 0.2)).toMatchObject([{ time: 5.004, send: "jump" }])
        })

        it("a start behind the end of the file does not count", () => {
            const { videos, n } = styled({ fromTime: 20 })
            expect(videos.now(n, 8000).time).toBeCloseTo(1)
        })

        it("names a video whose settings were changed once, from where it is", () => {
            const { videos, n } = styled({ speed: "1" })
            expect(videos.takeChanged()).toEqual([])
            const again = (mediaStyle: any, now: number) => videos.layers("main", [{ id: 1, path: A, mediaStyle }], now)[0].video
            expect(again({ speed: "2" }, 2000)).toBe(n)
            expect(videos.takeChanged()).toEqual([n])
            expect(videos.takeChanged()).toEqual([])
            expect(videos.now(n, 3000)).toMatchObject({ time: 5, speed: 2 })
            again({ speed: "2", filter: "invert(1)" }, 3000)
            expect(videos.takeChanged()).toEqual([])
            // also while it is paused, when FreeShow says nothing about it
            const p = styled({}, 2, { paused: true })
            p.videos.layers("main", [{ id: 1, path: A, mediaStyle: { softLoop: 1 } }], 5000)
            expect(p.videos.takeChanged()).toEqual([p.n])
            expect(p.videos.now(p.n, 6000)).toMatchObject({ time: 2, soft: 1, paused: true })
        })

        it("a changed number that has ended meanwhile is not named", () => {
            const { videos } = styled({})
            videos.layers("main", [{ id: 1, path: A, mediaStyle: { speed: "2" } }], 2000)
            videos.layers("main", [], 2100)
            expect(videos.takeChanged()).toEqual([])
        })
    })

    it("follows the slider in a paused video", () => {
        const { videos } = start({ paused: true })
        expect(run(videos, 1100, 5, (i) => 2 + i * 0.2, { paused: true }).map((m) => [m.send, m.time])).toEqual([2.2, 2.4, 2.6, 2.8].map((t) => ["jump", expect.closeTo(t)]))
        expect(run(videos, 1600, 5, () => 2.81, { paused: true })).toEqual([])
    })

    it("keeps a video that is heard in step once a second", () => {
        const { videos } = start({ muted: false })
        const said = run(videos, 1100, 50, (i) => (2.1 + i * 0.1) % 8, { muted: false })
        expect(said).toHaveLength(4)
        expect(said.every((m) => m.send === "tell" && m.sound)).toBe(true)
        expect(run(videos, 6100, 1, () => 7.1, { muted: true })).toMatchObject([{ sound: false, send: "tell" }])
    })

    it("leaves a video alone that fades out, belongs to another output or is part of a slide", () => {
        const { videos } = start()
        expect(run(videos, 1100, 20, () => 0, { paused: true, isFadingOut: true })).toEqual([])
        expect(run(videos, 3100, 5, () => 0, { type: "item" })).toEqual([])
        expect(videos.update(on("other", state(7, 4000)), 4000)).toEqual({ news: [], split: [] })
        expect(videos.update(null, 4000)).toEqual({ news: [], split: [] })
    })

    it("lets a video that is on its way out run on when FreeShow stops its sound", () => {
        const { videos, n } = start()
        videos.layers("main", [{ ...LAYER[0], leaving: true }], 1100)
        expect(run(videos, 1100, 3, () => 2.1, { paused: true })).toEqual([])
        expect(videos.now(n, 3000)).toMatchObject({ time: 4, paused: false })
        // it stays after all
        videos.layers("main", LAYER, 3000)
        expect(run(videos, 3000, 1, () => 6)).toMatchObject([{ time: 6.002, send: "jump" }])
    })

    it("gives the time to the newest of two layers with the same file", () => {
        const { videos, n } = start()
        const [old, fresh] = videos.layers("main", [...LAYER, { id: 5, path: A }], 1100)
        expect(old.video).toBe(n)
        expect(fresh.video).not.toBe(n)
        expect(videos.update(on("main", state(6, 1200)), 1200)).toMatchObject({ news: [{ id: fresh.video, send: "jump" }], split: [] })
    })

    it("knows the present time of every video for an engine that starts again", () => {
        const { videos, n } = start()
        run(videos, 1100, 30, (i) => 2.1 + i * 0.1)
        expect(videos.now(n, 4500).time).toBeCloseTo(5.5, 1)
        run(videos, 4600, 1, () => 3, { paused: true })
        expect(videos.now(n, 9000)).toMatchObject({ time: 3, paused: true })
    })
})

describe("EngineVideos, several outputs", () => {
    const both = (s: any, t: any = s) => ({ ...on("main", s), ...on("second", t) })
    const number = (videos: EngineVideos, id: string, now: number, layers: any[] = LAYER) => videos.layers(id, layers, now)[0].video
    const start = (more = {}) => {
        const videos = new EngineVideos()
        videos.update(both(state(2, 1000, more)), 1000)
        return { videos, n: number(videos, "main", 1000), m: number(videos, "second", 1030) }
    }

    it("the same file at the same place has one number", () => {
        const { n, m } = start()
        expect(m).toBe(n)
        // also before FreeShow says where it is
        const videos = new EngineVideos()
        expect(number(videos, "main", 1000)).toBe(number(videos, "second", 1200))
    })

    it("another file, loop setting, pause or place has its own", () => {
        const second = (more: any, time = 2, path = A) => {
            const videos = new EngineVideos()
            videos.update({ ...on("main", state(2, 1000)), ...on("second", state(time, 1000, more), path) }, 1000)
            return number(videos, "second", 1000, [{ id: 1, path }]) === number(videos, "main", 1000)
        }
        expect(second({})).toBe(true)
        expect(second({}, 2.7)).toBe(true)
        expect(second({}, 2.9)).toBe(false)
        expect(second({ loop: false })).toBe(false)
        expect(second({ paused: true })).toBe(false)
        expect(second({}, 2, "C:/b.mp4")).toBe(false)
        // the same file with other settings
        const videos = new EngineVideos()
        const slow = number(videos, "main", 1000, [{ id: 1, path: A, mediaStyle: { speed: "0.5" } }])
        expect(number(videos, "second", 1000)).not.toBe(slow)
        // sound on one of them is no reason
        expect(second({ muted: false })).toBe(true)
    })

    it("places on both sides of the end of a loop are close together", () => {
        const videos = new EngineVideos()
        videos.update(both(state(7.9, 1000), state(0.1, 1000)), 1000)
        expect(number(videos, "main", 1000)).toBe(number(videos, "second", 1000))
        expect(videos.update(both(state(7.95, 1050), state(0.15, 1050)), 1050).split).toEqual([])
    })

    it("a pause or jump of both is sent once", () => {
        const { videos, n } = start()
        const paused = videos.update(both(state(2.1, 1100, { paused: true })), 1100)
        expect(paused).toEqual({ news: [{ id: n, time: 2.1, paused: true, loop: true, sound: false, ...PLAIN, send: "tell" }], split: [] })
        const jumped = videos.update(both(state(6, 1200)), 1200)
        expect(jumped.news).toMatchObject([{ id: n, time: 6, send: "jump" }])
    })

    it("a pause of one gives it its own number, the other plays on", () => {
        const { videos, n } = start()
        const { news, split } = videos.update(both(state(2.1, 1100), state(2.1, 1100, { paused: true })), 1100)
        expect(split).toEqual(["second"])
        expect(news.filter((v) => v.send !== "keep")).toEqual([])
        const own = videos.numbers("second").get(1)!
        expect(own).not.toBe(n)
        expect(videos.numbers("main").get(1)).toBe(n)
        expect(videos.now(own, 3000)).toMatchObject({ time: 2.1, paused: true })
        expect(videos.now(n, 3000)).toMatchObject({ time: 4, paused: false })
        // the first output is not the special one
        const t = start()
        expect(t.videos.update(both(state(5, 1100), state(2.1, 1100)), 1100).split).toEqual(["main"])
        expect(t.videos.now(t.n, 1100).time).toBeCloseTo(2.1)
    })

    it("those that go their own way together share the new number", () => {
        const videos = new EngineVideos()
        const three = (s: any, t: any) => ({ ...both(s, t), ...on("third", t) })
        videos.update(three(state(2, 1000), state(2, 1000)), 1000)
        for (const id of ["main", "second", "third"]) number(videos, id, 1000)
        expect(videos.update(three(state(2.1, 1100), state(6, 1100)), 1100).split).toEqual(["second", "third"])
        expect(videos.numbers("second").get(1)).toBe(videos.numbers("third").get(1))
        expect(videos.numbers("main").get(1)).not.toBe(videos.numbers("third").get(1))
    })

    it("one that comes to where another already is joins it, but not while both just play", () => {
        const videos = new EngineVideos()
        const once = { loop: false }
        videos.update(on("main", state(4, 1000, once)), 1000)
        const n = number(videos, "main", 1000)
        // FreeShow does not know yet that the second one shows it too
        const m = number(videos, "second", 1000)
        expect(m).not.toBe(n)
        expect(videos.update(both(state(4.1, 1100, once)), 1100)).toMatchObject({ news: [{ id: n, send: "keep" }], split: ["second"] })
        expect(videos.numbers("second").get(1)).toBe(n)
        expect(videos.count).toBe(1)

        // they were paused one after the other
        const t = start()
        t.videos.update(both(state(2.1, 1100), state(2.1, 1100, { paused: true })), 1100)
        expect(t.videos.count).toBe(2)
        t.videos.update(both(state(2.1, 1200, { paused: true })), 1200)
        expect(t.videos.count).toBe(1)
        // drifting towards each other is no reason to move a picture
        const d = new EngineVideos()
        d.update(both(state(2, 1000), state(3, 1000)), 1000)
        number(d, "main", 1000)
        number(d, "second", 1000)
        for (let i = 1; i < 9; i++) d.update(both(state(2 + i * 0.1, 1000 + i * 100), state(3 + i * 0.06, 1000 + i * 100)), 1000 + i * 100)
        expect(d.count).toBe(2)
    })

    it("sound is on when one output is heard, and that one gives the time", () => {
        const { videos, n } = start()
        const { news } = videos.update(both(state(2.1, 1100), state(2.3, 1100, { muted: false })), 1100)
        expect(news).toEqual([{ id: n, time: 2.3, paused: false, loop: true, sound: true, ...PLAIN, send: "tell" }])
    })

    it("a video that fades out on one output goes on with the other", () => {
        const { videos, n } = start()
        videos.layers("main", [{ ...LAYER[0], leaving: true }], 1100)
        const { news, split } = videos.update(both(state(2.1, 1100, { paused: true, isFadingOut: true }), state(5, 1100)), 1100)
        expect(split).toEqual([])
        expect(news).toMatchObject([{ id: n, time: 5, send: "jump" }])
    })

    it("a crossfade that starts at slightly different moments uses two numbers", () => {
        const { videos, n } = start()
        const fade = (id: string, now: number) =>
            videos
                .layers(
                    id,
                    [
                        { ...LAYER[0], leaving: true },
                        { id: 7, path: "C:/b.mp4" }
                    ],
                    now
                )
                .map((l) => l.video)
        const first = fade("main", 1100)
        expect(first[0]).toBe(n)
        expect(fade("second", 1160)).toEqual(first)
    })

    it("a number ends with its last layer and is never used again", () => {
        const { videos, n } = start()
        videos.layers("main", [], 1100)
        expect(videos.count).toBe(1)
        videos.remove("second")
        expect(videos.count).toBe(0)
        expect(number(videos, "main", 1200)).not.toBe(n)
        expect(videos.showing(n)).toEqual([])
    })

    it("names the outputs that show a video", () => {
        const { videos, n } = start()
        number(videos, "third", 1000, [{ id: 1, path: "C:/b.mp4" }])
        expect(videos.showing(n)).toEqual(["main", "second"])
    })
})
