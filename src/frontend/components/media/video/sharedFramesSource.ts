import type { FrameSampler } from "./frameSampler"
import { ALIVE_INTERVAL_MS, MAX_IN_FLIGHT, MIN_FRAME_INTERVAL_MS, STALLED_AFTER_MS, sharedFrameSize, type FramePort, type SharedFrameRequest } from "./sharedFrames"

type Sampler = Pick<FrameSampler, "capture" | "destroy">
type Want = {
    path: string
    width: number
    video: HTMLVideoElement | null
    sampler: Sampler | null
    callback: number
    busy: boolean
    inFlight: number
    lastPicture: number
    lastPresented: number
    // the last read worked, so there is something to keep alive
    healthy: boolean
}
type Link = { outputId: string; port: FramePort; wants: Map<string, Want> }

/** Output side: takes small pictures of the videos this window plays, only while a preview or stage display asks for them. */
export class SharedFramesSource {
    // one per receiving window and output
    private links = new Map<string, Link>()
    // newest last: a file started again plays in a new element while the old one fades out
    private videos = new Map<string, HTMLVideoElement[]>()
    private timer: ReturnType<typeof setInterval> | null = null

    constructor(private createSampler: () => Sampler) {}

    register(outputId: string, path: string, video: HTMLVideoElement): () => void {
        const key = this.key(outputId, path)
        this.videos.set(key, [...(this.videos.get(key) || []), video])
        this.attachAll(outputId, path)
        return () => {
            const left = (this.videos.get(key) || []).filter((v) => v !== video)
            if (left.length) this.videos.set(key, left)
            else this.videos.delete(key)
            this.attachAll(outputId, path)
        }
    }

    /** null: this window is hidden, so its pictures would stall */
    setPort(linkId: string, outputId: string, port: FramePort | null) {
        this.dropLink(linkId)
        if (!port) return
        const link: Link = { outputId, port, wants: new Map() }
        this.links.set(linkId, link)
        port.onmessage = (e) => this.receive(link, e.data)
        port.start?.()
        if (!this.timer) this.timer = setInterval(() => this.keepAlive(), ALIVE_INTERVAL_MS)
    }

    private receive(link: Link, message: SharedFrameRequest) {
        const want = link.wants.get(message?.path)
        if (message?.type === "want") {
            if (want) {
                want.width = message.width
                void this.take(link, want)
                return
            }
            link.wants.set(message.path, { path: message.path, width: message.width, video: null, sampler: null, callback: 0, busy: false, inFlight: 0, lastPicture: 0, lastPresented: 0, healthy: false })
            this.attach(link, message.path)
        } else if (message?.type === "ack" && want) want.inFlight = Math.max(0, want.inFlight - 1)
        else if (message?.type === "stop" && want) {
            this.detach(want)
            link.wants.delete(message.path)
        }
    }

    private attachAll(outputId: string, path: string) {
        for (const link of this.links.values()) if (link.outputId === outputId) this.attach(link, path)
    }

    /** points a wanted file at its newest element */
    private attach(link: Link, path: string) {
        const want = link.wants.get(path)
        if (!want) return
        const video = this.videos.get(this.key(link.outputId, path))?.slice(-1)[0] || null
        if (want.video === video) return

        this.detach(want)
        if (!video) return
        want.video = video
        want.sampler = this.createSampler()
        want.lastPresented = Date.now()

        const presented = () => {
            if (want.video !== video) return
            want.callback = video.requestVideoFrameCallback(presented)
            want.lastPresented = Date.now()
            if (want.lastPresented - want.lastPicture >= MIN_FRAME_INTERVAL_MS) void this.take(link, want)
        }
        want.callback = video.requestVideoFrameCallback(presented)
        // a paused video presents nothing new
        void this.take(link, want)
    }

    private detach(want: Want) {
        if (want.video) want.video.cancelVideoFrameCallback(want.callback)
        want.sampler?.destroy()
        want.video = null
        want.sampler = null
        want.healthy = false
        want.busy = false
    }

    private async take(link: Link, want: Want) {
        const { video, sampler } = want
        if (!video || !sampler || want.busy || want.inFlight >= MAX_IN_FLIGHT || video.readyState < 2) return
        const size = sharedFrameSize(video.videoWidth, video.videoHeight, want.width)
        if (!size) return

        want.busy = true
        want.lastPicture = Date.now()
        const data = await sampler.capture(video, size.width, size.height)
        // replaced or stopped meanwhile
        if (want.sampler !== sampler) return
        want.busy = false
        want.healthy = !!data
        if (!data) return
        want.inFlight++
        link.port.postMessage({ type: "frame", path: want.path, ...size, data })
    }

    private keepAlive() {
        const now = Date.now()
        for (const link of this.links.values()) {
            for (const want of link.wants.values()) {
                if (!want.video || !want.healthy) continue
                if (!want.video.paused && now - want.lastPresented > STALLED_AFTER_MS) continue
                link.port.postMessage({ type: "alive", path: want.path })
            }
        }
    }

    private dropLink(linkId: string) {
        const link = this.links.get(linkId)
        if (!link) return
        for (const want of link.wants.values()) this.detach(want)
        link.port.onmessage = null
        link.port.close()
        this.links.delete(linkId)
    }

    private key(outputId: string, path: string) {
        return `${outputId}|${path}`
    }
}
