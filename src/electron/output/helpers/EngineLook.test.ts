import { describe, expect, it } from "vitest"
import { engineCourse, engineLook } from "./EngineLook"

describe("engineLook", () => {
    const look = (style: any, pixels = 1, around = "") => engineLook(style, pixels, around)

    it("says nothing about a video without settings", () => {
        expect(look(undefined)).toEqual({ look: {}, unknown: [] })
        // as FreeShow's getMediaStyle fills them in
        expect(look({ filter: "", flipped: false, flippedY: false, fit: "contain", fitOptions: { blurAmount: 6, blurOpacity: 0.3, fitPosition: "center" }, speed: "1" })).toEqual({ look: {}, unknown: [] })
    })

    it("takes fitting, flipping and the position of a cut picture", () => {
        expect(look({ fit: "fill", flipped: true }).look).toEqual({ fit: "fill", flip: [true, false] })
        expect(look({ fit: "cover", flippedY: true, fitOptions: { fitPosition: "0% 0%" } }).look).toEqual({ fit: "cover", flip: [false, true], at: 0 })
        expect(look({ fit: "cover", fitOptions: { fitPosition: "100% 100%" } }).look).toEqual({ fit: "cover", at: 1 })
        expect(look({ fit: "contain", fitOptions: { fitPosition: "100% 100%" } }).look).toEqual({})
    })

    it("takes the blurred bars, in pixels of the screen", () => {
        expect(look({ fit: "blur" }).look).toEqual({ fit: "blur", behind: [6, 0.3] })
        expect(look({ fit: "blur", fitOptions: { blurAmount: 0, blurOpacity: 0.5 } }, 1.5).look).toEqual({ fit: "blur", behind: [0, 0.5] })
        expect(look({ fit: "blur", fitOptions: { blurAmount: 10, blurOpacity: 0.5 } }, 1.5).look).toEqual({ fit: "blur", behind: [15, 0.5] })
    })

    it("reads the filters in their order", () => {
        const filter = "hue-rotate(90deg) invert(0.5) blur(4px) grayscale(1) sepia(0.2) brightness(1.4) contrast(150%) saturate(0) opacity(0.7)"
        expect(look({ filter }, 2)).toEqual({
            look: { filter: [["hue-rotate", 90], ["invert", 0.5], ["blur", 8], ["grayscale", 1], ["sepia", 0.2], ["brightness", 1.4], ["contrast", 1.5], ["saturate", 0], ["opacity", 0.7]] }, // prettier-ignore
            unknown: []
        })
    })

    it("adds the filter of the slide after the one of the video", () => {
        expect(look({ filter: "invert(1)" }, 1, "sepia(0.5) brightness(2)").look).toEqual({ filter: [["invert", 1], ["sepia", 0.5], ["brightness", 2]] }) // prettier-ignore
    })

    it("leaves out what the engine does not know or would refuse", () => {
        expect(look({ filter: "drop-shadow(1px 2px 3px red) brightness(2) blur(x) contrast(-1)", blend: "screen", fit: "round" })).toEqual({ look: { filter: [["brightness", 2]] }, unknown: ["drop-shadow", "blur", "contrast", "blend screen", "fit round"] })
        expect(look({ blend: "normal" }).unknown).toEqual([])
        const many = look({ filter: Array(15).fill("invert(1)").join(" ") })
        expect(many.look.filter).toHaveLength(12)
        expect(many.unknown).toEqual(["invert", "invert", "invert"])
    })
})

describe("engineCourse", () => {
    it("takes speed, start, end and the soft loop, also as text", () => {
        expect(engineCourse(undefined)).toEqual({ speed: 1, from: 0, to: 0, soft: 0 })
        expect(engineCourse({ speed: "1.5", fromTime: 2, toTime: "10", softLoop: 0.5 })).toEqual({ speed: 1.5, from: 2, to: 10, soft: 0.5 })
    })
    it("keeps to what a browser plays", () => {
        expect(engineCourse({ speed: "40" }).speed).toBe(16)
        expect(engineCourse({ speed: "0.01" }).speed).toBe(0.1)
        expect(engineCourse({ speed: "0" }).speed).toBe(1)
        // an end before the start does not count
        expect(engineCourse({ fromTime: 5, toTime: 3, softLoop: -1 })).toEqual({ speed: 1, from: 5, to: 0, soft: 0 })
    })
})
