import { describe, expect, it } from "vitest"
import { fadeOf, isFadeOut, LateFade } from "./lateFade"

const CURVE = [
    { offset: 0, opacity: 0 },
    { offset: 0.5, opacity: 0.2 },
    { offset: 1, opacity: 1 }
]

describe("LateFade", () => {
    it("shows nothing until the picture is there, however far the page's own fade is", () => {
        const fade = new LateFade(CURVE, 300)
        expect(fade.value(1000, 0.4)).toBe(0)
        expect(fade.value(1300, 1)).toBe(0)
    })

    it("then runs through the whole curve, also after the page's fade has ended", () => {
        const fade = new LateFade(CURVE, 300)
        fade.start(1250)
        expect(fade.value(1250, 0.9)).toBe(0)
        expect(fade.value(1325, 1)).toBeCloseTo(0.1)
        expect(fade.value(1400, 1)).toBeCloseTo(0.2)
        expect(fade.value(1475, 1)).toBeCloseTo(0.6)
        expect(fade.value(1550, 1)).toBe(1)
        expect(fade.value(9000, 0.7)).toBe(0.7)
    })

    it("starts only once", () => {
        const fade = new LateFade(CURVE, 300)
        fade.start(1000)
        fade.start(2000)
        expect(fade.value(2000, 1)).toBe(1)
    })

    it("fades out from where it is when it is interrupted, down to nothing", () => {
        const fade = new LateFade(CURVE, 300)
        fade.start(1000)
        expect(fade.value(1225, 1)).toBeCloseTo(0.6)
        fade.leave()
        expect(fade.value(1245, 1)).toBeCloseTo(0.6)
        expect(fade.value(1300, 0.7)).toBeCloseTo(0.42)
        expect(fade.value(1320, 0.4)).toBeCloseTo(0.24)
        expect(fade.value(1340, 0.1)).toBeCloseTo(0.06)
        expect(fade.value(1900, 0)).toBe(0)
    })

    it("goes on evenly when the page's own fade-out starts in the middle", () => {
        const fade = new LateFade(CURVE, 300)
        fade.start(1000)
        expect(fade.value(1225, 0.8)).toBeCloseTo(0.6)
        fade.leave(0.8)
        expect(fade.value(1245, 0.8)).toBeCloseTo(0.6)
        expect(fade.value(1300, 0.6)).toBeCloseTo(0.45)
    })

    it("comes back from where it is, not from nothing", () => {
        const fade = new LateFade(CURVE, 300)
        fade.start(1000)
        fade.value(5000, 1)
        fade.leave()
        for (const page of [0.85, 0.7, 0.55, 0.4]) expect(fade.value(5100, page)).toBeCloseTo(page)
        fade.back()
        expect(fade.value(5120, 0)).toBeCloseTo(0.4)
        expect(fade.value(5200, 0.5)).toBeCloseTo(0.7)
        expect(fade.value(5400, 1)).toBe(1)
        fade.leave()
        expect(fade.value(5500, 0.9)).toBeCloseTo(0.9)
    })

    it("waits one reading when a fade-out falls to nothing at once, the page may be calling it back", () => {
        const fade = new LateFade(CURVE, 300)
        fade.start(1000)
        fade.value(5000, 1)
        fade.leave()
        for (const page of [0.85, 0.7, 0.55, 0.4]) fade.value(5100, page)
        expect(fade.value(5120, 0.001)).toBeCloseTo(0.4)
        expect(fade.value(5140, 0.002)).toBeCloseTo(0.002)
        // the end of an ordinary fade
        const other = new LateFade(CURVE, 300)
        other.start(1000)
        other.value(5000, 1)
        other.leave()
        for (const page of [0.85, 0.7, 0.55, 0.4, 0.25, 0.1]) other.value(5100, page)
        expect(other.value(5120, 0)).toBe(0)
    })

    it("reads the fade that has just started, not one that still hangs on the element", () => {
        const animation = (animationName: string, from: number, to: number) => ({
            animationName,
            effect: { getKeyframes: () => [from, to].map((opacity, computedOffset) => ({ opacity: String(opacity), computedOffset })), getTiming: () => ({ duration: 300 }) }
        })
        const element: any = { getAnimations: () => [animation("in", 0, 1), animation("out", 0.5, 0)] }
        expect(fadeOf(element, "out")).toEqual({
            curve: [
                { offset: 0, opacity: 0.5 },
                { offset: 1, opacity: 0 }
            ],
            duration: 300
        })
        expect(isFadeOut(fadeOf(element, "in")!.curve)).toBe(false)
        expect(fadeOf(element, "other")).toBe(null)
    })

    it("knows the two directions", () => {
        expect(isFadeOut(CURVE)).toBe(false)
        expect(isFadeOut([...CURVE].reverse().map((k) => ({ ...k, offset: 1 - k.offset })))).toBe(true)
    })

    it("leaves a video alone that is all the way in", () => {
        const fade = new LateFade(CURVE, 300)
        fade.start(1000)
        expect(fade.value(5000, 1)).toBe(1)
        fade.leave()
        expect(fade.value(5100, 0.8)).toBeCloseTo(0.8)
    })
})
