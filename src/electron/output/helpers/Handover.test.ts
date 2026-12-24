import { afterEach, beforeEach, describe, expect, it, vi } from "vitest"
import { Handover } from "./Handover"

describe("Handover", () => {
    beforeEach(() => void vi.useFakeTimers())
    afterEach(() => void vi.useRealTimers())
    const wait = (ms: number) => vi.advanceTimersByTimeAsync(ms)

    function setup() {
        const state = { ready: false }
        const released = vi.fn()
        return { state, released, handover: new Handover(released), ready: () => state.ready }
    }

    it("holds an output until its page is complete", async () => {
        const t = setup()
        t.handover.hold("a", t.ready)
        await wait(1000)
        expect([t.handover.has("a"), t.handover.has("b")]).toEqual([true, false])
        expect(t.released).not.toHaveBeenCalled()
        t.state.ready = true
        await wait(100)
        expect(t.handover.has("a")).toBe(false)
        expect(t.released.mock.calls).toEqual([["a"]])
        await wait(10_000)
        expect(t.released).toHaveBeenCalledTimes(1)
    })

    it("but not for long", async () => {
        const t = setup()
        t.handover.hold("a", t.ready)
        await wait(5100)
        expect(t.handover.has("a")).toBe(false)
        expect(t.released).toHaveBeenCalledTimes(1)
    })

    it("does what waits for it afterwards, or at once when nothing is held", async () => {
        const t = setup()
        const log: string[] = []
        t.released.mockImplementation(() => log.push(`released, held ${t.handover.has("a")}`))
        t.handover.when("a", () => log.push("at once"))
        t.handover.hold("a", t.ready)
        t.handover.when("a", () => log.push("waited"))
        expect(log).toEqual(["at once"])
        t.state.ready = true
        await wait(100)
        expect(log).toEqual(["at once", "released, held false", "waited"])
    })

    it("a new hold starts the time again; an ended one says nothing", async () => {
        const t = setup()
        t.handover.hold("a", t.ready)
        await wait(4000)
        t.handover.hold("a", t.ready)
        await wait(4000)
        expect(t.handover.has("a")).toBe(true)
        t.handover.end("a")
        await wait(6000)
        expect(t.handover.has("a")).toBe(false)
        expect(t.released).not.toHaveBeenCalled()
    })
})
