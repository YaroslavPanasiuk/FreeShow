import { describe, expect, it } from "vitest"
import { engineCanServe, engineStreams, follows, type Served } from "./EngineStreams"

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
