import { beforeEach, describe, expect, it } from "vitest"
import { EngineRefusals } from "./EngineRefusals"

const FORMAT = "video format not supported: hevc yuv420p10le (C:/bad.mp4)"
const READ = "cannot open the video: No such file or directory (Y:/bad.mp4)"
const BAD = "C:/bad.mp4"
const playing = (...on: [string, string, object?][]) => Object.fromEntries(on.map(([path, output, more]) => [`${path}_${output}`, { currentTime: 1, ...more }]))

describe("EngineRefusals", () => {
    let r: EngineRefusals
    beforeEach(() => void (r = new EngineRefusals()))

    it("lets an output go back when the bad video has gone, also after its fade-out", () => {
        r.update(playing([BAD, "main"]))
        r.video("main", BAD, FORMAT, 0)
        expect([r.has("main"), r.waiting]).toEqual([true, true])
        expect(r.free(5000)).toEqual([])
        r.update(playing([BAD, "main", { isFadingOut: true }], ["C:/good.mp4", "main"]))
        expect(r.free(6000)).toEqual([])
        r.update(playing(["C:/good.mp4", "main"]))
        expect(r.free(6100)).toEqual([])
        expect(r.free(7000)).toEqual([])
        expect(r.free(7100)).toEqual(["main"])
        expect([r.has("main"), r.waiting]).toEqual([false, false])
        expect(r.free(9000)).toEqual([])
    })

    it("waits again when the video comes back within that second", () => {
        r.video("main", BAD, FORMAT, 0)
        r.update({})
        expect(r.free(100)).toEqual([])
        r.update(playing([BAD, "main"]))
        expect(r.free(900)).toEqual([])
        r.update({})
        expect(r.free(1200)).toEqual([])
        expect(r.free(2200)).toEqual(["main"])
    })

    it("keeps each output apart, and the same file in a text box does not count", () => {
        r.video("main", BAD, FORMAT, 0)
        r.video("two", BAD, FORMAT, 0)
        r.update(playing([BAD, "two"], [BAD, "main", { type: "item" }]))
        r.free(0)
        expect(r.free(1000)).toEqual(["main"])
        expect([r.has("main"), r.has("two")]).toEqual([false, true])
    })

    it("knows a format for good and a file it could not read for half a minute", () => {
        r.video("main", BAD, FORMAT, 0)
        r.video("main", "Y:/away.mp4", READ, 0)
        expect(r.known(["C:/good.mp4", BAD], 9e9)).toBe(BAD)
        expect(r.known(["Y:/away.mp4"], 29_000)).toBe("Y:/away.mp4")
        expect(r.known(["Y:/away.mp4"], 31_000)).toBeUndefined()
        expect(r.known(["C:/good.mp4"], 1)).toBeUndefined()
    })

    it("does not change to and fro when nobody says that the bad video is playing", () => {
        r.video("main", BAD, FORMAT, 0)
        r.free(0)
        expect(r.free(1000)).toEqual(["main"])
        r.video("main", BAD, FORMAT, 1500)
        r.free(1500)
        expect(r.free(60_000)).toEqual([])
        expect([r.has("main"), r.waiting]).toEqual([true, false])
        r.forget("main")
        expect(r.has("main")).toBe(false)
    })

    it("the same bad video soon after it ended is no reason to stay away", () => {
        r.video("main", BAD, FORMAT, 0)
        r.free(0)
        r.free(1000)
        r.update(playing([BAD, "main"]))
        r.video("main", BAD, "", 2000)
        r.update({})
        r.free(3000)
        expect(r.free(4000)).toEqual(["main"])
        expect(r.known([BAD], 9e9)).toBe(BAD)
    })

    it("another bad video after a while is a new case", () => {
        r.video("main", BAD, FORMAT, 0)
        r.free(0)
        r.free(1000)
        r.video("main", BAD, FORMAT, 20_000)
        r.free(20_000)
        expect(r.free(21_000)).toEqual(["main"])
    })

    it("an output that cannot be shown at all stays until it is switched off", () => {
        r.output("main")
        r.free(0)
        expect(r.free(99_000)).toEqual([])
        r.video("main", BAD, FORMAT, 100_000) // does not make it better
        r.free(100_000)
        expect(r.free(199_000)).toEqual([])
        r.forget("main")
        expect(r.has("main")).toBe(false)
    })
})
