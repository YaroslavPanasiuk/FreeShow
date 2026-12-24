import { describe, expect, it, vi } from "vitest"
import { EnginePictures, pictureReader, type EnginePicture } from "./EnginePictures"

function bytes(path: string, fill: number, width = 4, height = 2) {
    const name = Buffer.from(path, "utf8")
    const data = Buffer.alloc((width * height * 3) / 2, fill)
    const head = Buffer.alloc(20)
    ;[0x43505346, width, height, name.length, data.length].forEach((n, i) => head.writeUInt32LE(n, i * 4))
    return Buffer.concat([head, name, data])
}
const picture = (path: string, n = 0): EnginePicture => ({ path, width: 4, height: 2, data: new Uint8Array([n]).buffer })

describe("pictureReader", () => {
    function setup() {
        const got: EnginePicture[] = []
        const broken = vi.fn()
        return { got, broken, read: pictureReader((p) => got.push(p), broken) }
    }

    it("puts a picture together wherever it was cut", () => {
        const all = Buffer.concat([bytes("C:/Відео/a.mp4", 7), bytes("b", 9, 2, 2)])
        for (let cut = 0; cut <= all.length; cut++) {
            const t = setup()
            t.read(all.subarray(0, cut))
            t.read(all.subarray(cut))
            expect(t.got.map((p) => [p.path, p.width, p.height, p.data.byteLength, new Uint8Array(p.data)[0]])).toEqual([
                ["C:/Відео/a.mp4", 4, 2, 12, 7],
                ["b", 2, 2, 6, 9]
            ])
        }
    })

    it("reads byte by byte, and several pictures at once", () => {
        const one = setup()
        for (const b of bytes("a", 1)) one.read(Buffer.from([b]))
        expect(one.got.length).toBe(1)
        const many = setup()
        many.read(Buffer.concat([bytes("a", 1), bytes("a", 2), bytes("a", 3)]))
        expect(many.got.map((p) => new Uint8Array(p.data)[0])).toEqual([1, 2, 3])
    })

    it("stops at anything that is not a picture", () => {
        for (const bad of [Buffer.alloc(20, 1), bytes("a", 1).fill(0xff, 16, 20)]) {
            const t = setup()
            t.read(bad)
            t.read(bytes("a", 1))
            expect(t.broken).toHaveBeenCalledTimes(1)
            expect(t.got).toEqual([])
        }
    })
})

describe("EnginePictures", () => {
    function setup() {
        const widths: number[] = []
        const pictures = new EnginePictures((w) => widths.push(w))
        pictures.setVideos("main", ["v", "a", "b"])
        const receiver = (id: string) => {
            const sent: any[] = []
            const r = pictures.add(id, (m) => sent.push(m))
            return { sent, tell: r, shown: () => sent.filter((m) => m.type === "frame").map((m) => new Uint8Array(m.data)[0]) }
        }
        return { widths, pictures, receiver }
    }

    it("asks for the largest wish, and for nothing when the last one leaves", () => {
        const t = setup()
        const a = t.receiver("a")
        const b = t.receiver("b")
        a.tell({ type: "want", path: "v", width: 320 })
        b.tell({ type: "want", path: "v", width: 640 })
        a.tell({ type: "want", path: "v", width: 400 })
        b.tell({ type: "stop", path: "v" })
        t.pictures.remove("a")
        expect(t.widths).toEqual([320, 640, 400, 0])
    })

    it("sends a picture only to those who want this video", () => {
        const t = setup()
        const a = t.receiver("a")
        const b = t.receiver("b")
        a.tell({ type: "want", path: "v", width: 320 })
        b.tell({ type: "want", path: "other", width: 320 })
        t.pictures.show(picture("v", 1))
        expect(a.sent).toEqual([{ type: "frame", path: "v", width: 4, height: 2, nv12: true, data: picture("v", 1).data }])
        expect(b.sent).toEqual([])
    })

    it("does not pile up pictures: the newest waits for an answer", () => {
        const t = setup()
        const a = t.receiver("a")
        a.tell({ type: "want", path: "v", width: 320 })
        for (let i = 1; i <= 5; i++) t.pictures.show(picture("v", i))
        expect(a.shown()).toEqual([1, 2])
        a.tell({ type: "ack", path: "v" })
        expect(a.shown()).toEqual([1, 2, 5])
        a.tell({ type: "ack", path: "v" })
        a.tell({ type: "ack", path: "v" })
        expect(a.shown()).toEqual([1, 2, 5])
    })

    it("gives a newcomer the last picture at once", () => {
        const t = setup()
        t.pictures.show(picture("v", 1))
        const a = t.receiver("a")
        a.tell({ type: "want", path: "v", width: 320 })
        expect(a.shown()).toEqual([1])
    })

    it("keeps the last picture of both videos of a crossfade, until they are gone", () => {
        const t = setup()
        t.pictures.show(picture("a", 1))
        t.pictures.show(picture("b", 2))
        t.pictures.show(picture("a", 3))
        const r = t.receiver("r")
        r.tell({ type: "want", path: "a", width: 320 })
        r.tell({ type: "want", path: "b", width: 320 })
        expect(r.shown()).toEqual([3, 2])
        t.pictures.setVideos("main", ["b"])
        t.pictures.show(picture("a", 4))
        expect([...t.pictures.last.keys()]).toEqual(["b"])
    })

    it("tells the pages about a standing picture, only about videos on screen", () => {
        const t = setup()
        const r = t.receiver("r")
        r.tell({ type: "want", path: "a", width: 320 })
        r.tell({ type: "want", path: "b", width: 320 })
        t.pictures.alive()
        expect(r.sent).toEqual([])
        t.pictures.show(picture("a", 1))
        t.pictures.alive()
        t.pictures.alive()
        expect(r.sent.slice(1)).toEqual([{ type: "alive", path: "a" }, { type: "alive", path: "a" }])
        t.pictures.setVideos("main", [])
        t.pictures.alive()
        expect(r.sent).toHaveLength(3)
    })

    it("ignores nonsense from a page", () => {
        const t = setup()
        const a = t.receiver("a")
        for (const m of [null, {}, { type: "want" }, { type: "want", path: "v", width: "x" }, { type: "ack", path: "v" }]) a.tell(m as any)
        expect(t.widths).toEqual([])
    })

    it("keeps a picture as long as one output shows its video", () => {
        const pictures = new EnginePictures(() => {})
        const picture = (path: string) => ({ path, width: 2, height: 2, data: new ArrayBuffer(6) })
        pictures.setVideos("main", ["a", "b"])
        pictures.setVideos("second", ["a"])
        for (const path of ["a", "b", "c"]) pictures.show(picture(path))
        expect(pictures.of("main").map((p) => p.path)).toEqual(["a", "b"])
        expect(pictures.of("second").map((p) => p.path)).toEqual(["a"])
        pictures.setVideos("main", [])
        expect([...pictures.last.keys()]).toEqual(["a"])
        expect(pictures.of("main")).toEqual([])
    })
})
