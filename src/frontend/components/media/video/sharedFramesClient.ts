import { PENDING_LIMIT_MS, RECONNECT_AFTER_MS, SILENT_AFTER_MS, type FramePort, type SharedFrame, type SharedFrameReply, type SharedFrameRequest } from "./sharedFrames"

// "shared": show the pictures, "own": play the file. Until the first call: wait.
export type SharedFrameMode = "shared" | "own"
type Handlers = { onMode: (mode: SharedFrameMode) => void; onFrame: (frame: SharedFrame) => void }
type Subscriber = Handlers & { width: number; since: number; mode: SharedFrameMode | null }
// from: the window whose pictures are shown
type File = { subscribers: Set<Subscriber>; width: number; heard: number; from: string }
type Port = { port: FramePort; order: number }
// unavailable: the main process answered that there is nothing to link to
type Link = { ports: Map<string, Port>; unavailable: boolean; files: Map<string, File>; requested: number }

const TICK_MS = 250

/** Preview or stage display side: one link per output, shared by everything in this window that shows its files. A captured output plays each file in a window of its own, so a link has a port to each. Falls back to playing the file whenever pictures are missing. */
export class SharedFramesClient {
    private links = new Map<string, Link>()
    private timer: ReturnType<typeof setInterval> | null = null
    private order = 0

    /** request asks the main process for a link; the answers arrive through setPort */
    constructor(private request: (outputId: string) => void) {}

    /** returns the function that ends the subscription */
    subscribe(outputId: string, path: string, width: number, handlers: Handlers): () => void {
        let link = this.links.get(outputId)
        const isNew = !link
        if (!link) {
            link = { ports: new Map(), unavailable: false, files: new Map(), requested: Date.now() }
            this.links.set(outputId, link)
        }
        let file = link.files.get(path)
        if (!file) {
            file = { subscribers: new Set(), width: 0, heard: 0, from: "" }
            link.files.set(path, file)
        }
        const subscriber: Subscriber = { ...handlers, width, since: Date.now(), mode: null }
        file.subscribers.add(subscriber)
        this.updateWidth(link, path, file)

        if (isNew) this.request(outputId)
        if (link.unavailable) this.setMode(subscriber, "own")
        if (!this.timer) this.timer = setInterval(() => this.tick(), TICK_MS)

        return () => this.unsubscribe(outputId, path, subscriber)
    }

    private unsubscribe(outputId: string, path: string, subscriber: Subscriber) {
        const link = this.links.get(outputId)
        const file = link?.files.get(path)
        if (!link || !file?.subscribers.delete(subscriber)) return

        if (file.subscribers.size) {
            this.updateWidth(link, path, file)
            return
        }
        link.files.delete(path)
        this.post(link, { type: "stop", path })
        if (link.files.size) return

        for (const linkId of [...link.ports.keys()]) this.closePort(link, linkId)
        this.links.delete(outputId)
        if (!this.links.size && this.timer) {
            clearInterval(this.timer)
            this.timer = null
        }
    }

    /** linkId names the window at the other end. Without a port that window is gone, without a linkId there is none. */
    setPort(outputId: string, linkId: string, port: FramePort | null) {
        const link = this.links.get(outputId)
        if (!link) {
            port?.close()
            return
        }
        for (const id of linkId ? [linkId] : [...link.ports.keys()]) this.closePort(link, id)
        if (port) link.ports.set(linkId, { port, order: ++this.order })
        link.unavailable = !link.ports.size
        if (link.unavailable) {
            for (const file of link.files.values()) for (const s of file.subscribers) this.setMode(s, "own")
            return
        }
        if (!port) return
        port.onmessage = (e) => this.receive(link, linkId, port, e.data)
        port.start?.()
        for (const [path, file] of link.files) port.postMessage({ type: "want", path, width: file.width })
    }

    private receive(link: Link, linkId: string, port: FramePort, message: SharedFrameReply) {
        if (link.ports.get(linkId)?.port !== port) return
        const file = link.files.get(message?.path)
        if (message?.type === "frame") {
            // pictures that are not shown still count as received
            port.postMessage({ type: "ack", path: message.path })
            if (!file || !this.isNewest(link, linkId, file)) return
            file.from = linkId
            file.heard = Date.now()
            for (const s of [...file.subscribers]) {
                s.onFrame({ width: message.width, height: message.height, data: message.data, nv12: message.nv12 })
                this.setMode(s, "shared")
            }
        } else if (message?.type === "alive" && file?.from === linkId) file.heard = Date.now()
    }

    /** a file started again plays in a new window while the old one still runs */
    private isNewest(link: Link, linkId: string, file: File) {
        const shown = link.ports.get(file.from)
        if (!shown || Date.now() - file.heard > SILENT_AFTER_MS) return true
        return link.ports.get(linkId)!.order >= shown.order
    }

    private tick() {
        const now = Date.now()
        for (const [outputId, link] of [...this.links]) {
            let silent = true
            for (const file of link.files.values()) {
                const fileSilent = now - file.heard > SILENT_AFTER_MS
                if (!fileSilent) silent = false
                for (const s of [...file.subscribers]) {
                    if (s.mode === "shared" && fileSilent) this.setMode(s, "own")
                    else if (!s.mode && now - s.since >= PENDING_LIMIT_MS) this.setMode(s, "own")
                }
            }
            // the output may have been shown, hidden or recreated since
            if (silent && now - link.requested > RECONNECT_AFTER_MS) {
                link.requested = now
                this.request(outputId)
            }
        }
    }

    private setMode(s: Subscriber, mode: SharedFrameMode) {
        if (s.mode === mode) return
        s.mode = mode
        s.onMode(mode)
    }

    private updateWidth(link: Link, path: string, file: File) {
        const width = Math.max(...[...file.subscribers].map((s) => s.width))
        if (width === file.width) return
        file.width = width
        this.post(link, { type: "want", path, width })
    }

    private post(link: Link, message: SharedFrameRequest) {
        for (const { port } of link.ports.values()) port.postMessage(message)
    }

    private closePort(link: Link, linkId: string) {
        const entry = link.ports.get(linkId)
        if (!entry) return
        entry.port.onmessage = null
        entry.port.close()
        link.ports.delete(linkId)
    }
}
