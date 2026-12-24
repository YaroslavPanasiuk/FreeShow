import type { Display, Rectangle } from "electron"
import { app, screen } from "electron"
import { spawn } from "node:child_process"
import net from "node:net"
import path from "node:path"
import { toApp } from "../.."
import { OUTPUT } from "../../../types/Channels"
import { SenderThread } from "../../capture/SenderThread"
import { NdiSender } from "../../ndi/NdiSender"
import { wait } from "../../utils/helpers"
import { OutputHelper } from "../OutputHelper"
import { EngineClock, type ClockLayer } from "./EngineClock"
import { EngineLink } from "./EngineLink"
import { EnginePictures, pictureReader } from "./EnginePictures"
import { engineCanServe, engineStreams, follows, type Served } from "./EngineStreams"
import { MediaLayers } from "./MediaLayers"
import { OutputLifecycle } from "./OutputLifecycle"
import { RenderGroups } from "./RenderGroups"
import { SharedFrames } from "./SharedFrames"

// Prototype, off unless FS_ENGINE holds the path of the native output engine (Windows only).
// The engine plays the background video and shows the output's screen; the output's capture surface draws the rest.

const PROGRAM = process.platform === "win32" ? process.env.FS_ENGINE || "" : ""
const ALONE_SECONDS = 120 // without FreeShow the picture stays this long
const PAUSE_MS = 500
// without a preview only a last picture is needed, for the moment when the engine ends unexpectedly
const LAST_PICTURE = { width: 640, every: 500 }
const PREVIEW_EVERY_MS = 30
const ALIVE_EVERY_MS = 500 // as an output window does (sharedFrames.ts)
const VENDORS: { [id: number]: string } = { 0x10de: "nvidia", 0x8086: "intel", 0x1002: "amd" }

type Layer = ClockLayer & { alpha: number }
type Running = { id: string; pipe: string; size: { width: number; height: number }; sending: string; fed: Set<string>; link: EngineLink; clock: EngineClock; videos: string[]; alive: NodeJS.Timeout | null; display: Display; pictures: EnginePictures; told: number; shown: boolean; pictureSocket: net.Socket | null }

export class Engine {
    private static running: Running | null = null
    private static gaveUp = false
    private static hooked = false
    private static requests = new Map<string, number>() // by output; a later start or stop replaces an earlier start
    private static stopping: Promise<unknown> = Promise.resolve()
    private static videoReady: { outputId: string; resolve: () => void } | null = null
    private static textSize = ""

    static active(outputId: string) {
        return this.running?.id === outputId
    }

    /** the page that draws the text is laid out like the output on this screen, in its real pixels */
    static display(outputId: string) {
        return this.active(outputId) ? this.running!.display : null
    }

    static showsMedia(outputId: string) {
        return this.active(outputId) && !!this.running?.videos.length
    }

    /** nothing else is captured from this output than what the engine can give */
    static canServe(outputId: string) {
        return engineCanServe(this.served(outputId))
    }

    /** a hidden NDI output that gets the picture of the engine's screen, so it needs no video of its own */
    static feeds(outputId: string) {
        return !!this.running && !this.active(outputId) && RenderGroups.rendererOf(outputId) === this.running.id
    }

    private static served(id: string): Served {
        const output = OutputHelper.getOutput(id)
        const capture = output?.captureOptions
        return { id, captures: capture?.options, ndi: !!NdiSender.NDI[id]?.sender, invisible: !!output?.invisible, transparent: !!output?.transparent, size: output?.sendSize || output?.intendedBounds, fps: capture?.framerates?.ndi || 1 }
    }

    /** other outputs show this output's picture, or need something else from it, or at another rate */
    static updateStreams() {
        const run = this.running
        if (!run) return
        RenderGroups.recheck()
        // one that has just left gets pictures until its own page is complete
        const leaving = [...run.fed].filter((id) => !this.feeds(id) && OutputLifecycle.handover.has(id))
        const streams = engineStreams([...OutputLifecycle.groupMembers(run.id), ...leaving].map((id) => this.served(id)))
        run.link.setStreams(streams)
        this.send(run, streams.map((s) => s.id))
    }

    /** its own page is complete */
    static left(id: string) {
        this.running?.fed.delete(id)
        this.lastFed.delete(id)
        this.updateStreams()
    }
    private static lastFed = new Set<string>()

    private static send(run: Running, ids: string[]) {
        if (ids.join() === run.sending) return
        run.sending = ids.join()
        this.log(`NDI pictures from the engine for: ${run.sending || "none"}`)
        SenderThread.post(ids.length ? { type: "engineFrames", pipe: `${run.pipe}-frames`, ids } : { type: "engineFramesEnd" })
        toApp(OUTPUT, { channel: "ENGINE_SENDS", data: ids })
    }

    /** these outputs show another page now, or their own again */
    static groupsChanged(ids: string[]) {
        if (!PROGRAM) return
        for (const id of ids) {
            if (this.active(id)) continue
            const feeds = this.feeds(id)
            const fed = this.running?.fed || this.lastFed
            MediaLayers.refresh(id)
            if (feeds) OutputLifecycle.handover.end(id)
            else if (fed.has(id)) OutputLifecycle.handover.hold(id, () => MediaLayers.complete(id))
            if (feeds) fed.add(id)
            SharedFrames.refresh(id)
        }
        this.updateStreams()
    }

    /** the output is on screen; only an output filling a whole screen is taken over, and only one */
    static start(outputId: string, bounds: Rectangle) {
        if (!PROGRAM || this.running || this.gaveUp) return
        this.hook()
        const request = this.newRequest(outputId)
        // the last engine may still be closing its window and pipe
        void Promise.all([this.findGpu(), this.stopping]).then(() => {
            if (request === this.requests.get(outputId)) this.begin(outputId, bounds)
        })
    }

    private static newRequest(outputId: string) {
        const n = (this.requests.get(outputId) || 0) + 1
        this.requests.set(outputId, n)
        return n
    }

    private static begin(outputId: string, bounds: Rectangle) {
        const output = OutputHelper.getOutput(outputId)
        if (this.running || !output?.window || output.window.isDestroyed() || !output.window.isVisible()) return
        if (output.invisible || !this.canServe(outputId) || !OutputLifecycle.mediaLayersAvailable()) return
        const display = screen.getAllDisplays().find((d) => d.bounds.x === bounds.x && d.bounds.y === bounds.y && d.bounds.width === bounds.width && d.bounds.height === bounds.height)
        if (!display) return

        const area = screen.dipToScreenRect(null, display.bounds)
        const at = `${Math.round(area.x + area.width / 2)},${Math.round(area.y + area.height / 2)}`
        const pipe = `freeshow-engine-${outputId}`
        // made for a capture or for sharing; the engine needs it in the size of the screen
        OutputLifecycle.handover.end(outputId)
        OutputLifecycle.destroyCaptureSurface(outputId)
        const clock = new EngineClock(outputId)
        clock.update(this.states)
        const link: EngineLink = new EngineLink(
            {
                connect: () => net.connect(`\\\\.\\pipe\\${pipe}`),
                launch: () => {
                    try {
                        const stats = process.env.FS_ENGINE_STATS ? ["--stats", process.env.FS_ENGINE_STATS] : []
                        const p = spawn(PROGRAM, [...stats, "--at", at, "--pipe", pipe, "--gpu", this.gpu, "--max-seconds", process.env.FS_ENGINE_MAX_SECONDS || "0", "--alone-seconds", String(ALONE_SECONDS)], { stdio: ["ignore", "ignore", "pipe"] })
                        p.stderr?.on("data", (d) => this.log(String(d).trim()))
                        p.on("exit", (code) => link.exited(code))
                        p.on("error", (err) => {
                            this.log(err.message)
                            link.exited(null)
                        })
                        return true
                    } catch (err) {
                        this.log(String(err))
                        return false
                    }
                }
            },
            {
                connected: () => {
                    this.connected(run, pipe)
                    OutputLifecycle.requestRepaint(outputId)
                },
                lost: () => this.lost(run),
                shown: () => {
                    run.shown = true
                    this.tellWindow(run)
                    SharedFrames.refresh(outputId)
                },
                // the page waits for this before it lets the last background go
                playing: (id) => this.tick(outputId, id),
                failed: (reason) => {
                    this.log(`not used any more: ${reason}`)
                    this.gaveUp = true
                    this.leave(outputId)
                },
                log: (text) => this.log(text)
            },
            (id) => clock.now(id)
        )
        const run: Running = { id: outputId, pipe, size: { width: Math.round(area.width), height: Math.round(area.height) }, sending: "", fed: new Set(), link, clock, videos: [], alive: null, display, pictures: new EnginePictures((width) => (width ? link.setPictures(width, PREVIEW_EVERY_MS) : link.setPictures(LAST_PICTURE.width, LAST_PICTURE.every))), told: 0, shown: false, pictureSocket: null }
        this.running = run
        run.alive = setInterval(() => run.shown && run.pictures.alive(), ALIVE_EVERY_MS)
        link.setPictures(LAST_PICTURE.width, LAST_PICTURE.every)
        this.log(`output ${outputId} is shown by the engine on ${this.gpu}`)
        // this page draws everything but the video; the window behind the engine goes on by itself
        OutputLifecycle.createCaptureSurface(outputId)
        if (output.captureOptions) output.captureOptions.window = OutputHelper.renderWindow(output) || output.window
        RenderGroups.setLeader(outputId, (id) => follows(this.served(id), run.size))
        this.updateStreams()
    }

    private static connected(run: Running, pipe: string) {
        const socket = net.connect(`\\\\.\\pipe\\${pipe}-pictures`)
        run.pictureSocket = socket
        socket.on(
            "data",
            pictureReader(
                (picture) => {
                    run.pictures.show(picture)
                    // it waits behind the engine, so the screen is not black for a moment when the engine ends
                    if (!run.shown || Date.now() - run.told < LAST_PICTURE.every) return
                    run.told = Date.now()
                    this.tellWindow(run)
                },
                () => socket.destroy(new Error("not a picture"))
            )
        )
        // without them the pages play the file themselves
        socket.on("error", (err) => this.log(`no small pictures: ${err.message}`))
    }

    private static lost(run: Running) {
        const wasShown = run.shown
        run.shown = false
        if (wasShown) this.tellWindow(run)
        run.pictureSocket?.destroy()
        run.pictureSocket = null
        if (this.running === run) SharedFrames.refresh(run.id)
    }

    // the normal window plays no video while the engine shows it; the last picture stands there until it has to go on
    private static tellWindow(run: Running) {
        const window = OutputHelper.getOutput(run.id)?.window
        if (!window || window.isDestroyed()) return
        window.webContents.send(OUTPUT, { channel: "ENGINE_SHOWS", data: { outputId: run.id, active: run.shown, pictures: [...run.pictures.last.values()] } })
    }

    /** the normal window shows the first frame of its own video again */
    static windowPlays(outputId: string) {
        if (this.videoReady?.outputId === outputId) this.videoReady.resolve()
    }

    /** where the preview and stage displays get their pictures while the engine shows the output */
    static picturesOf(outputId: string): EnginePictures | null {
        return (this.active(outputId) || this.feeds(outputId)) && this.running!.shown ? this.running!.pictures : null
    }

    /** layers are bottom to top; at: when the page read their opacity */
    static scene(outputId: string, layers: Layer[], fill: number[], at: number) {
        const run = this.running
        if (!run || run.id !== outputId) return
        for (const { path: file, mediaStyle: style = {} } of layers) {
            if (style.filter || style.flipped || style.flippedY || (style.speed && Number(style.speed) !== 1)) this.log(`shown without its settings: ${path.basename(file)}`)
        }
        run.videos = layers.map((l) => l.path)
        run.pictures.setVideos(run.videos)
        run.link.setScene(
            run.clock.layers(layers).map((l, i) => ({ ...l, alpha: layers[i].alpha })),
            fill,
            at
        )
        // the window's page may have been loaded since
        if (run.shown) this.tellWindow(run)
        OutputLifecycle.updateRenderBackground(outputId)
    }

    static text(outputId: string, texture: { release: () => void }, handle: Buffer | null, width: number, height: number) {
        if (!this.active(outputId) || !handle) return texture.release()
        const size = `${width}x${height}`
        if (size !== this.textSize) this.log(`text picture ${size}`)
        this.textSize = size
        this.running!.link.sendText(texture, handle.readBigUInt64LE().toString(16), width, height)
    }

    /** back to the normal output window; staysVisible: the engine leaves only when that window has a picture; closing: nobody needs its page any more */
    static stop(outputId: string, { staysVisible = false, closing = false } = {}) {
        if (!PROGRAM) return
        this.newRequest(outputId)
        if (!this.active(outputId)) return
        const run = this.running!
        const ready = staysVisible && run.shown && run.videos.length ? new Promise<void>((resolve) => (this.videoReady = { outputId, resolve })) : undefined
        const ended = run.link.stop(ready)
        this.leave(outputId, ended, closing)
    }

    /** maybe to another screen */
    static moved(outputId: string, bounds: Rectangle) {
        if (!this.active(outputId)) return
        this.stop(outputId)
        this.start(outputId, bounds)
    }

    private static leave(outputId: string, ended: Promise<unknown> = Promise.resolve(), closing = false) {
        if (!this.active(outputId)) return
        const run = this.running!
        this.running = null
        if (run.alive) clearInterval(run.alive)
        this.lost(run)
        SharedFrames.refresh(outputId)
        this.stopping = ended.then(() => wait(PAUSE_MS))
        this.lastFed = run.fed
        this.send(run, [])
        RenderGroups.setLeader(null)
        OutputLifecycle.destroyCaptureSurface(outputId)
        if (!closing) OutputLifecycle.engineLeft(outputId, run.videos.length > 0)
    }

    /** FreeShow's playing states, also while no engine runs, for the next one */
    private static states: any = null
    static playing(states: any) {
        if (!PROGRAM) return
        this.states = states
        const run = this.running
        if (!run) return
        for (const { id, send, ...clock } of run.clock.update(states)) if (send !== "keep") run.link.setClock(id, clock, send === "jump")
    }

    /** opacities during a fade, read by the page at every refresh */
    static alpha(outputId: string, at: number, values: [number, number][]) {
        if (this.active(outputId)) this.running!.link.setAlpha(at, values)
    }

    // only to the page that draws the text: the window behind has no media layers
    private static tick(outputId: string, slot: number) {
        const page = OutputHelper.getOutput(outputId)?.captureWindow
        if (page && !page.isDestroyed()) page.webContents.send(OUTPUT, { channel: "MEDIA_TICK", data: { outputId, slot } })
    }

    // a text picture can only be handed over on the card FreeShow draws on
    private static gpu = "auto"
    private static hook() {
        if (this.hooked) return
        this.hooked = true
        app.on("will-quit", () => this.running?.link.stop())
    }
    private static async findGpu() {
        if (this.gpu !== "auto") return
        const info: any = await app.getGPUInfo("complete").catch(() => null)
        const used = info?.gpuDevice?.find((g: any) => g.active)
        this.gpu = VENDORS[used?.vendorId] || "auto"
    }

    private static log(text: string) {
        console.info(`[ENGINE] ${text}`)
    }
}
