import { describe, expect, it } from "vitest"
import { EngineClock } from "./EngineClock"

const state = (currentTime: number, at: number, more = {}) => ({ "C:/a.mp4_main": { currentTime, at, duration: 8, paused: false, loop: true, muted: true, type: "background", ...more } })
const LAYER = [{ id: 1, path: "C:/a.mp4" }]

/** FreeShow's states every 100 ms; returns the messages other than "keep" */
function run(clock: EngineClock, from: number, count: number, time: (i: number) => number, more = {}) {
    const said: any[] = []
    for (let i = 0; i < count; i++) said.push(...clock.update(state(time(i), from + i * 100, more), from + i * 100 + 2))
    return said.filter((m) => m.send !== "keep")
}

describe("EngineClock", () => {
    const start = (more = {}, at = 1000) => {
        const clock = new EngineClock("main")
        clock.update(state(2, at, more), at)
        const [layer] = clock.layers(LAYER, at + 50)
        return { clock, layer }
    }

    it("tells a new video where FreeShow is at this moment", () => {
        expect(start().layer).toEqual({ id: 1, path: "C:/a.mp4", time: 2.05, paused: false, loop: true, sound: false })
        expect(start({ paused: true, loop: false, muted: false }).layer).toEqual({ id: 1, path: "C:/a.mp4", time: 2, paused: true, loop: false, sound: true })
        // close to the end of a loop
        const clock = new EngineClock("main")
        clock.update(state(7.98, 1000), 1000)
        expect(clock.layers(LAYER, 1050)[0].time).toBeCloseTo(0.03)
    })

    it("starts where the video is set to start when FreeShow does not play it yet", () => {
        const clock = new EngineClock("main")
        expect(clock.layers([{ id: 1, path: "C:/a.mp4", startAt: 12 }], 1000)[0]).toMatchObject({ time: 12, paused: false, loop: true, sound: false })
        expect(clock.layers([{ id: 2, path: "C:/b.mp4", mediaStyle: { fromTime: 3 } }], 1000)[0]).toMatchObject({ time: 3 })
        expect(clock.layers([{ id: 3, path: "C:/c.mp4" }], 1000)[0]).toMatchObject({ time: 0 })
    })

    it("sends nothing while a silent video plays, also when a loop takes a little longer", () => {
        const { clock } = start()
        // 8 s of film, 8.06 s of clock
        expect(run(clock, 1100, 300, (i) => Math.min(7.99, (2.1 + i * 0.1) % 8.06))).toEqual([])
    })

    it("sends pausing, going on and the loop at once, without a jump", () => {
        const { clock } = start()
        expect(run(clock, 1100, 1, () => 2.1, { paused: true })).toEqual([{ id: 1, time: 2.1, paused: true, loop: true, sound: false, send: "tell" }])
        expect(run(clock, 1200, 100, () => 2.1, { paused: true })).toEqual([])
        expect(run(clock, 11200, 1, () => 2.1)).toMatchObject([{ paused: false, send: "tell" }])
        expect(run(clock, 11300, 1, () => 2.2, { loop: false })).toMatchObject([{ loop: false, send: "tell" }])
    })

    it("sends a jump when the time is not where it should be", () => {
        const { clock } = start()
        expect(run(clock, 1100, 3, (i) => 5 + i * 0.1)).toMatchObject([{ time: 5.002, send: "jump" }])
        expect(run(clock, 1400, 3, (i) => 1 + i * 0.1)).toMatchObject([{ time: 1.002, send: "jump" }])
        // a video trimmed at both ends starts again
        expect(run(clock, 1700, 60, (i) => 1.3 + ((i * 0.1) % 4))).toHaveLength(1)
    })

    it("follows the slider in a paused video", () => {
        const { clock } = start({ paused: true })
        expect(run(clock, 1100, 5, (i) => 2 + i * 0.2, { paused: true }).map((m) => [m.send, m.time])).toEqual([2.2, 2.4, 2.6, 2.8].map((t) => ["jump", expect.closeTo(t)]))
        expect(run(clock, 1600, 5, () => 2.81, { paused: true })).toEqual([])
    })

    it("keeps a video that is heard in step once a second", () => {
        const { clock } = start({ muted: false })
        const said = run(clock, 1100, 50, (i) => (2.1 + i * 0.1) % 8, { muted: false })
        expect(said).toHaveLength(4)
        expect(said.every((m) => m.send === "tell" && m.sound)).toBe(true)
        expect(run(clock, 6100, 1, () => 7.1, { muted: true })).toMatchObject([{ sound: false, send: "tell" }])
    })

    it("leaves a video alone that fades out, belongs to another output or is part of a slide", () => {
        const { clock } = start()
        expect(run(clock, 1100, 20, () => 0, { paused: true, isFadingOut: true })).toEqual([])
        expect(run(clock, 3100, 5, () => 0, { type: "item" })).toEqual([])
        expect(clock.update({ "C:/a.mp4_other": state(7, 4000)["C:/a.mp4_main"] }, 4000)).toEqual([])
        expect(clock.update(null, 4000)).toEqual([])
    })

    it("lets a video that is on its way out run on when FreeShow stops its sound", () => {
        const { clock } = start()
        clock.layers([{ ...LAYER[0], leaving: true }], 1100)
        expect(run(clock, 1100, 3, () => 2.1, { paused: true })).toEqual([])
        expect(clock.now(1, 3000)).toMatchObject({ time: 4, paused: false })
        // it stays after all
        clock.layers(LAYER, 3000)
        expect(run(clock, 3000, 1, () => 6)).toMatchObject([{ time: 6.002, send: "jump" }])
    })

    it("gives the time to the newest of two layers with the same file", () => {
        const { clock } = start()
        clock.layers([...LAYER, { id: 5, path: "C:/a.mp4" }], 1100)
        expect(clock.update(state(6, 1200), 1200)).toMatchObject([{ id: 5, send: "jump" }])
    })

    it("knows the present time of every layer for an engine that starts again", () => {
        const { clock } = start()
        run(clock, 1100, 30, (i) => 2.1 + i * 0.1)
        expect(clock.now(1, 4500).time).toBeCloseTo(5.5, 1)
        run(clock, 4600, 1, () => 3, { paused: true })
        expect(clock.now(1, 9000)).toMatchObject({ time: 3, paused: true })
    })
})
