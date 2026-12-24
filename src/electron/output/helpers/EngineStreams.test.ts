import { describe, expect, it } from "vitest"
import { engineCanServe, engineStreams, follows, ownPictures, type Served } from "./EngineStreams"

const SCREEN = { width: 3840, height: 2160 }
const output = (more: Partial<Served> = {}): Served => ({ id: "a", captures: { ndi: true, omt: false, recorder: false }, ndi: true, invisible: true, transparent: false, size: { width: 1920, height: 1080 }, fps: 50, ...more })

describe("EngineStreams", () => {
    it("the engine serves an output that needs nothing but NDI", () => {
        expect(engineCanServe(output())).toBe(true)
        expect(engineCanServe(output({ captures: undefined, ndi: false }))).toBe(true)
        expect(engineCanServe(output({ captures: { ndi: false, stage: false } }))).toBe(true)
    })

    it.each(["omt", "blackmagic", "server", "stage", "webrtc", "rtmp", "recorder"])("not when %s needs its pictures too", (key) => {
        expect(engineCanServe(output({ captures: { ndi: true, [key]: true } }))).toBe(false)
        expect(engineCanServe(output({ captures: { ndi: false, [key]: true } }))).toBe(false)
    })

    it("not with transparency, which needs a page of its own", () => {
        expect(engineCanServe(output({ transparent: true }))).toBe(false)
    })

    it("only hidden NDI outputs no larger than the screen join the engine's output", () => {
        expect(follows(output(), SCREEN)).toBe(true)
        expect(follows(output({ size: SCREEN }), SCREEN)).toBe(true)
        expect(follows(output({ size: { width: 3842, height: 2160 } }), SCREEN)).toBe(false)
        expect(follows(output({ invisible: false }), SCREEN)).toBe(false)
        expect(follows(output({ ndi: false }), SCREEN)).toBe(false)
        expect(follows(output({ captures: { ndi: true, recorder: true } }), SCREEN)).toBe(false)
        // the capture has not started yet
        expect(follows(output({ captures: undefined }), SCREEN)).toBe(false)
    })

    describe("hidden NDI outputs with their own picture", () => {
        const main = { id: "main", size: SCREEN }
        /** outputs with the same letter look the same; "?" is not known yet */
        const looks = (l: { [id: string]: string }) => (a: string, b: string) => (l[a] === "?" || l[b] === "?" ? null : l[a] === l[b])
        const own = (outputs: Served[], l: { [id: string]: string }, screens = [main], now: string[] = []) => ownPictures(outputs, screens, looks({ main: "m", ...l }), now)

        it("one that looks different gets its own, one that looks like a screen follows it", () => {
            expect(own([output()], { a: "x" })).toEqual(["a"])
            expect(own([output()], { a: "m" })).toEqual([])
            // too large to follow
            expect(own([output({ size: { width: 4096, height: 2160 } })], { a: "m" })).toEqual(["a"])
        })

        it("none without a screen", () => {
            expect(own([output()], { a: "x" }, [])).toEqual([])
            expect(own([output()], { a: "x" }, [], ["a"])).toEqual([])
        })

        it("only those the engine can serve", () => {
            expect(own([output({ ndi: false })], { a: "x" })).toEqual([])
            expect(own([output({ transparent: true })], { a: "x" })).toEqual([])
            expect(own([output({ invisible: false })], { a: "x" })).toEqual([])
            expect(own([output({ captures: { ndi: true, recorder: true } })], { a: "x" }, [main], ["a"])).toEqual([])
        })

        it("of two that look the same the larger one gets it, the other follows", () => {
            const small = output({ id: "small", size: { width: 1280, height: 720 } })
            expect(own([small, output()], { a: "x", small: "x" })).toEqual(["a"])
            expect(own([small, output()], { a: "x", small: "y" })).toEqual(["a", "small"])
            // equal ones do not change places
            expect(own([output(), output({ id: "b" })], { a: "x", b: "x" }, [main], ["b"])).toEqual(["b"])
        })

        it("stays as it is until it is known what it looks like", () => {
            expect(own([output()], { a: "?" })).toEqual([])
            expect(own([output()], { a: "?" }, [main], ["a"])).toEqual(["a"])
        })

        it("four at most", () => {
            const five = ["a", "b", "c", "d", "e"]
            expect(own(five.map((id) => output({ id })), Object.fromEntries(five.map((id) => [id, id])))).toEqual(["a", "b", "c", "d"])
        })
    })

    it("asks for a stream per NDI output, at its own size and rate", () => {
        const main = output({ id: "main", invisible: false, size: SCREEN, fps: 1 })
        expect(engineStreams("main", [main, output({ id: "b", fps: 29.97 })])).toEqual([
            { id: "main", output: "main", width: 3840, height: 2160, fps: 1 },
            { id: "b", output: "main", width: 1920, height: 1080, fps: 29.97 }
        ])
        expect(engineStreams("main", [output({ id: "main", ndi: false, captures: undefined })])).toEqual([])
        expect(engineStreams("main", [output({ captures: { ndi: false } })])).toEqual([])
        expect(engineStreams("main", [output({ size: undefined })])).toEqual([])
    })
})
