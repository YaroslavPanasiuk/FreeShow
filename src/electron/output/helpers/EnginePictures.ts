// Small pictures of the video the native output engine shows, for the preview and stage displays. No Electron in here, so it can be tested on its own.
// The pages use the same messages as for pictures from an output window (sharedFrames.ts).

export type EnginePicture = { path: string; width: number; height: number; data: ArrayBuffer }

// mark, width, height, bytes of the path, bytes of the picture; then the path and the picture (pictures.cpp)
const HEAD_BYTES = 20
const MARK = 0x43505346
const LONGEST_PATH = 65536
const LARGEST = 1280 * 1280 * 1.5

/** takes what arrives from the pipe, cut anywhere */
export function pictureReader(onPicture: (p: EnginePicture) => void, onBroken: () => void) {
    let chunks: Buffer[] = []
    let have = 0
    let head: number[] | null = null
    let broken = false

    return (chunk: Buffer) => {
        if (broken) return
        chunks.push(chunk)
        have += chunk.length
        for (;;) {
            const need = head ? head[3] + head[4] : HEAD_BYTES
            if (have < need) return
            const all = chunks.length === 1 ? chunks[0] : Buffer.concat(chunks)
            chunks = [all.subarray(need)]
            have -= need
            if (!head) {
                head = [0, 1, 2, 3, 4].map((i) => all.readUInt32LE(i * 4))
                const [mark, width, height, pathBytes, bytes] = head
                if (mark !== MARK || pathBytes > LONGEST_PATH || bytes > LARGEST || bytes !== (width * height * 3) / 2) {
                    broken = true
                    chunks = []
                    onBroken()
                    return
                }
                continue
            }
            const [, width, height, pathBytes] = head
            head = null
            // a copy of its own: the rest of the chunk must not travel with it
            const data = new Uint8Array(all.subarray(pathBytes, need)).buffer
            onPicture({ path: all.toString("utf8", 0, pathBytes), width, height, data })
        }
    }
}

const MAX_IN_FLIGHT = 2
type Want = { width: number; inFlight: number; waiting: EnginePicture | null }
type Receiver = { send: (message: any) => void; wants: Map<string, Want> }

export class EnginePictures {
    /** the newest one of every video on screen */
    readonly last = new Map<string, EnginePicture>()
    private paths = new Map<string, string[]>() // of every output
    private receivers = new Map<string, Receiver>()
    /** the largest one that is wanted; 0 for none */
    width = 0

    constructor(private setWidth: (width: number) => void) {}

    /** returns what to call with the page's messages */
    add(id: string, send: (message: any) => void) {
        const receiver: Receiver = { send, wants: new Map() }
        this.receivers.set(id, receiver)
        this.update()
        return (message: any) => {
            if (this.receivers.get(id) === receiver) this.receive(receiver, message)
        }
    }

    remove(id: string) {
        if (this.receivers.delete(id)) this.update()
    }

    show(picture: EnginePicture) {
        // one may still arrive after its video has gone
        if (this.isShown(picture.path)) this.last.set(picture.path, picture)
        for (const r of this.receivers.values()) this.post(r, picture)
    }

    /** the videos this output shows */
    setVideos(output: string, paths: string[]) {
        this.paths.set(output, paths)
        for (const path of [...this.last.keys()]) if (!this.isShown(path)) this.last.delete(path)
    }

    /** the newest ones of this output's videos */
    of(output: string) {
        return [...this.last.values()].filter((p) => this.paths.get(output)?.includes(p.path))
    }

    private isShown(path: string) {
        return [...this.paths.values()].some((paths) => paths.includes(path))
    }

    /** a paused video sends no pictures; without this the pages would take the engine for lost and play the file */
    alive() {
        for (const r of this.receivers.values()) for (const path of r.wants.keys()) if (this.last.has(path)) r.send({ type: "alive", path })
    }

    private receive(r: Receiver, message: any) {
        const path = message?.path
        if (typeof path !== "string") return
        const want = r.wants.get(path)
        if (message.type === "want" && message.width > 0) {
            if (want) want.width = message.width
            else {
                r.wants.set(path, { width: message.width, inFlight: 0, waiting: null })
                const last = this.last.get(path)
                if (last) this.post(r, last)
            }
        } else if (message.type === "stop") r.wants.delete(path)
        else if (message.type === "ack" && want) {
            want.inFlight = Math.max(0, want.inFlight - 1)
            const next = want.waiting
            want.waiting = null
            if (next) this.post(r, next)
            return
        } else return
        this.update()
    }

    private post(r: Receiver, p: EnginePicture) {
        const want = r.wants.get(p.path)
        if (!want) return
        if (want.inFlight >= MAX_IN_FLIGHT) {
            want.waiting = p
            return
        }
        want.inFlight++
        r.send({ type: "frame", path: p.path, width: p.width, height: p.height, nv12: true, data: p.data })
    }

    private update() {
        const width = Math.max(0, ...[...this.receivers.values()].flatMap((r) => [...r.wants.values()].map((w) => w.width)))
        if (width === this.width) return
        this.width = width
        this.setWidth(width)
    }
}
