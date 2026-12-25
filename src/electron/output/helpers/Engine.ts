import type { Display, Rectangle } from "electron"
import { app, screen } from "electron"
import path from "node:path"
import { toApp } from "../.."
import { ToMain } from "../../../types/IPC/ToMain"
import { OUTPUT } from "../../../types/Channels"
import { CaptureHelper } from "../../capture/CaptureHelper"
import { SenderThread } from "../../capture/SenderThread"
import { sendToMain } from "../../IPC/main"
import { NdiSender } from "../../ndi/NdiSender"
import { OutputHelper } from "../OutputHelper"
import { EngineHost, logEngine } from "./EngineHost"
import { engineLook } from "./EngineLook"
import { EnginePictures } from "./EnginePictures"
import { engineChoice, engineProgram } from "./EngineProgram"
import { EngineRefusals } from "./EngineRefusals"
import { engineCanServe, engineStreams, follows, ownPictures, type Served } from "./EngineStreams"
import { EngineVideos, type VideoLayer } from "./EngineVideos"
import { MediaLayers } from "./MediaLayers"
import { OutputLifecycle } from "./OutputLifecycle"
import { RenderGroups } from "./RenderGroups"
import { SharedFrames } from "./SharedFrames"

// Experimental, off unless it is switched on in the settings (Windows only).
// The engine plays the background videos and shows the outputs that fill a screen; the capture surface of each output draws the rest.
// A hidden NDI output takes the picture of a screen that looks the same, or else the engine draws one for it.

const MAX_SCREENS = 4 // as many as the engine takes
// without a preview only a last picture is needed, for the moment when the engine ends unexpectedly
const LAST_PICTURE = { width: 640, every: 500 }
const PREVIEW_EVERY_MS = 30
const SCENE_WITHIN_MS = 500 // its videos come right after a page is complete
const LOOKS_AFTER_MS = 300 // a change of content reaches the outputs one after the other
const ALIVE_EVERY_MS = 500 // as an output window does (sharedFrames.ts)
const COME_BACK_EVERY_MS = 250

type Layer = VideoLayer & { alpha: number }
/** display: null for a hidden output; size: in real pixels; files: the videos it shows; shown: the engine has its complete picture on screen; told: when its window last got a picture */
type Entry = { id: string; display: Display | null; size: { width: number; height: number }; fps: number; files: string[]; shown: boolean; told: number; sceneKnown: boolean; textSize: string }

export class Engine {
    private static outputs = new Map<string, Entry>()
    private static refusals = new EngineRefusals()
    private static returning: NodeJS.Timeout | null = null
    private static bounds = new Map<string, Rectangle>() // of the outputs that are switched on
    private static gaveUp = false
    private static problem = "" // why FreeShow shows the outputs itself, for the settings
    private static hooked = false
    private static requests = new Map<string, number>() // by output; a later start or stop replaces an earlier start
    private static stopping = new Map<string, Promise<unknown>>()
    private static windowReady = new Map<string, () => void>()
    // hidden NDI outputs that get their pictures from an engine output, until their own page is complete again
    private static fed = new Map<string, string>()
    private static sending = ""
    private static noted = new Set<string>()
    private static alive: NodeJS.Timeout | null = null
    private static looking: NodeJS.Timeout | null = null

    private static videos = new EngineVideos()
    private static pictures = new EnginePictures((width) => this.askPictures(width))
    private static host = new EngineHost(
        {
            connected: () => this.outputs.forEach((o) => OutputLifecycle.requestRepaint(o.id)),
            lost: () => this.outputs.forEach((o) => this.notShown(o)),
            shown: (id) => this.nowShown(id),
            // the page waits for this before it lets the last background go
            playing: (id, layer) => this.tick(id, layer),
            videoFailed: (video, reason) => {
                const file = this.videos.pathOf(video)
                if (file) for (const id of this.videos.showing(video)) this.refuseVideo(id, file, reason)
            },
            outputFailed: (id) => {
                this.refuse(id)
                this.tell("an output could not be shown", false)
            },
            failed: (reason, lasting) => {
                this.tell(reason, lasting)
                this.gaveUp = true
                for (const o of [...this.outputs.values()]) {
                    // the next try is up to the user
                    if (o.display) this.refusals.output(o.id)
                    this.leave(o.id)
                }
                this.gaveUp = lasting
                // an engine that could not be ended may still cover them
                for (const id of this.bounds.keys()) this.windowOf(id)?.moveTop()
            },
            picture: (picture) => {
                this.pictures.show(picture)
                // it waits behind the engine, so the screen is not black for a moment when the engine ends
                for (const o of this.outputs.values()) if (o.shown && o.files.includes(picture.path) && Date.now() - o.told >= LAST_PICTURE.every) this.tellWindow(o)
            }
        },
        (video) => this.videos.now(video)
    )

    /** for the settings */
    static state() {
        return { ...engineChoice(), problem: this.problem }
    }

    private static tell(problem: string, lasting: boolean) {
        this.problem = problem
        sendToMain(ToMain.TOAST, lasting ? "toast.engine_unusable" : "toast.engine_stopped")
    }

    static active(outputId: string) {
        return this.outputs.has(outputId)
    }

    /** the page that draws the text is laid out like the output on this screen, in its real pixels */
    static display(outputId: string) {
        return this.outputs.get(outputId)?.display || null
    }

    static showsMedia(outputId: string) {
        return !!this.outputs.get(outputId)?.files.length
    }

    /** nothing else is captured from this output than what the engine can give */
    static canServe(outputId: string) {
        return engineCanServe(this.served(outputId))
    }

    /** a hidden NDI output that gets the picture of another engine output, so it needs no video of its own */
    static feeds(outputId: string) {
        return !!this.sourceOf(outputId)
    }

    private static sourceOf(outputId: string) {
        return this.outputs.has(outputId) ? undefined : this.outputs.get(RenderGroups.rendererOf(outputId))
    }

    private static served(id: string): Served {
        const output = OutputHelper.getOutput(id)
        const capture = output?.captureOptions
        return { id, captures: capture?.options, ndi: !!NdiSender.NDI[id]?.sender, invisible: !!output?.invisible, transparent: !!output?.transparent, size: output?.sendSize || output?.intendedBounds, fps: capture?.framerates?.ndi || 1 }
    }

    /** other outputs show the picture of an engine output, or need something else from it, or at another rate */
    static updateStreams() {
        if (!engineProgram() || (!this.outputs.size && !this.sending)) return
        RenderGroups.recheck()
        const streams = [...this.outputs.keys()].flatMap((id) => {
            // one that has just left gets pictures until its own page is complete
            const leaving = [...this.fed].filter(([other, source]) => source === id && !this.feeds(other) && OutputLifecycle.handover.has(other)).map(([other]) => other)
            return engineStreams(
                id,
                [...OutputLifecycle.groupMembers(id), ...leaving].map((m) => this.served(m))
            )
        })
        this.host.link?.setStreams(streams)
        this.send(streams.map((s) => s.id))
        this.looksChanged()
    }

    /** the hidden outputs may need a picture of their own now, or none any more */
    static looksChanged() {
        if (!engineProgram() || this.looking || !this.outputs.size) return
        this.looking = setTimeout(() => {
            this.looking = null
            this.shareOut()
        }, LOOKS_AFTER_MS)
    }

    private static shareOut() {
        if (this.gaveUp) return // all of them are leaving
        const [screens, hidden] = [true, false].map((s) => [...this.outputs.values()].filter((o) => !!o.display === s))
        const all = OutputHelper.getKeys()
            .filter((id) => !this.refusals.has(id))
            .map((id) => this.served(id))
        const own = ownPictures(
            all,
            screens,
            (a, b) => RenderGroups.sameLook(a, b),
            hidden.map((o) => o.id)
        )
        for (const { id, size, fps } of hidden) {
            const now = this.served(id).size
            // another size or rate is another output for the engine
            if (!own.includes(id) || now?.width !== size.width || now.height !== size.height || fps !== CaptureHelper.configuredFramerate(id)) this.leave(id)
        }
        for (const id of own) if (!this.active(id)) this.beginHidden(id)
    }

    private static beginHidden(outputId: string) {
        const size = this.served(outputId).size!
        const fps = CaptureHelper.configuredFramerate(outputId)
        OutputLifecycle.handover.end(outputId)
        this.fed.delete(outputId)
        this.enter({ id: outputId, display: null, size: { width: size.width, height: size.height }, fps })
        this.host.add({ id: outputId, size: [size.width, size.height], fps })
        this.lead()
        // its page is there already and goes on drawing everything but the video
        MediaLayers.toEngine(outputId)
        this.updateStreams()
        SharedFrames.refresh(outputId)
        OutputLifecycle.requestRepaint(outputId)
    }

    private static enter(output: Pick<Entry, "id" | "display" | "size" | "fps">) {
        if (!this.outputs.size) this.askPictures(this.pictures.width)
        this.outputs.set(output.id, { ...output, files: [], shown: false, told: 0, sceneKnown: false, textSize: "" })
        this.alive ??= setInterval(() => [...this.outputs.values()].some((o) => o.shown) && this.pictures.alive(), ALIVE_EVERY_MS)
    }

    /** its own page is complete */
    static left(id: string) {
        this.fed.delete(id)
        this.updateStreams()
    }

    private static send(ids: string[]) {
        if (ids.join() === this.sending) return
        this.sending = ids.join()
        logEngine(`NDI pictures from the engine for: ${this.sending || "none"}`)
        SenderThread.post(ids.length ? { type: "engineFrames", pipe: this.host.framesPipe, ids } : { type: "engineFramesEnd" })
        toApp(OUTPUT, { channel: "ENGINE_SENDS", data: ids })
    }

    /** these outputs show another page now, or their own again */
    static groupsChanged(ids: string[]) {
        if (!engineProgram()) return
        // before its own page starts a video that it does not need
        if (ids.some((id) => !this.active(id) && !this.sourceOf(id))) this.shareOut()
        for (const id of ids) {
            if (this.active(id)) continue
            const source = this.sourceOf(id)
            MediaLayers.refresh(id)
            if (source) OutputLifecycle.handover.end(id)
            else if (this.fed.has(id)) OutputLifecycle.handover.hold(id, () => MediaLayers.complete(id))
            if (source) this.fed.set(id, source.id)
            SharedFrames.refresh(id)
        }
        this.updateStreams()
    }

    /** the output is on screen; only one that fills a whole screen is taken over */
    static start(outputId: string, bounds: Rectangle) {
        if (!engineProgram()) return
        this.bounds.set(outputId, bounds)
        if (this.gaveUp || this.active(outputId) || this.refusals.has(outputId)) return
        if (!this.hooked) app.on("will-quit", () => this.host.quit())
        this.hooked = true
        const request = this.newRequest(outputId)
        const stopping = this.stopping.get(outputId)
        void Promise.resolve(stopping)
            .then(() => this.host.ready())
            .then(() => {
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
        if (this.gaveUp || this.active(outputId) || !output?.window || output.window.isDestroyed() || !output.window.isVisible()) return
        if (output.invisible || !this.canServe(outputId) || !OutputLifecycle.mediaLayersAvailable()) return
        const display = screen.getAllDisplays().find((d) => d.bounds.x === bounds.x && d.bounds.y === bounds.y && d.bounds.width === bounds.width && d.bounds.height === bounds.height)
        if (!display || [...this.outputs.values()].filter((o) => o.display).length >= MAX_SCREENS) return

        const area = screen.dipToScreenRect(null, display.bounds)
        // made for a capture or for sharing; the engine needs it in the size of the screen
        OutputLifecycle.handover.end(outputId)
        OutputLifecycle.destroyCaptureSurface(outputId)
        this.enter({ id: outputId, display, size: { width: Math.round(area.width), height: Math.round(area.height) }, fps: display.displayFrequency })
        this.host.add({ id: outputId, at: [Math.round(area.x + area.width / 2), Math.round(area.y + area.height / 2)] })
        // this page draws everything but the video; the window behind the engine goes on by itself
        OutputLifecycle.createCaptureSurface(outputId)
        if (output.captureOptions) output.captureOptions.window = OutputHelper.renderWindow(output) || output.window
        this.lead()
        this.updateStreams()
    }

    // an engine output always draws its own text, so it never shows the page of another one
    private static lead() {
        RenderGroups.setLeaders([...this.outputs.keys()], (leader, id) => follows(this.served(id), this.outputs.get(leader)!.size))
    }

    private static askPictures(width: number) {
        if (width) this.host.setPictures(width, PREVIEW_EVERY_MS)
        else this.host.setPictures(LAST_PICTURE.width, LAST_PICTURE.every)
    }

    private static nowShown(id: string) {
        const entry = this.outputs.get(id)
        if (!entry) return
        entry.shown = true
        this.problem = ""
        this.tellWindow(entry)
        SharedFrames.refresh(id)
    }

    private static notShown(entry: Entry) {
        if (entry.shown) {
            entry.shown = false
            this.tellWindow(entry)
        }
        SharedFrames.refresh(entry.id)
    }

    // the normal window plays no video while the engine shows it; the last picture stands there until it has to go on
    private static tellWindow(entry: Entry) {
        entry.told = Date.now()
        const window = entry.display && OutputHelper.getOutput(entry.id)?.window
        if (!window || window.isDestroyed()) return
        window.webContents.send(OUTPUT, { channel: "ENGINE_SHOWS", data: { outputId: entry.id, active: entry.shown, pictures: this.pictures.of(entry.id) } })
    }

    private static windowOf(id: string) {
        const window = OutputHelper.getOutput(id)?.window
        return window && !window.isDestroyed() && window.isVisible() ? window : null
    }

    /** the normal window shows the first frame of its own video again */
    static windowPlays(outputId: string) {
        this.windowReady.get(outputId)?.()
    }

    /** where the preview and stage displays get their pictures while the engine shows the output */
    static picturesOf(outputId: string): EnginePictures | null {
        return (this.outputs.get(outputId) || this.sourceOf(outputId))?.shown ? this.pictures : null
    }

    /** layers are bottom to top; at: when the page read their opacity */
    static scene(outputId: string, layers: Layer[], fill: number[], at: number) {
        const entry = this.outputs.get(outputId)
        if (!entry) return
        const bad = this.refusals.known(layers.map((l) => l.path))
        if (bad) return this.refuseVideo(outputId, bad)
        const pixels = entry.display ? entry.size.width / entry.display.bounds.width : 1
        const looks = layers.map((l) => {
            const { look, unknown } = engineLook(l.mediaStyle, pixels, l.around)
            const note = `shown without ${unknown.join(", ")}: ${path.basename(l.path)}`
            if (unknown.length && !this.noted.has(note)) logEngine(note)
            if (unknown.length) this.noted.add(note)
            return look
        })
        entry.sceneKnown = true
        entry.files = layers.map((l) => l.path)
        this.pictures.setVideos(outputId, entry.files)
        const numbered = this.videos.layers(outputId, layers)
        this.host.link?.setScene(
            outputId,
            numbered.map((l, i) => ({ id: l.id, video: l.video, path: l.path, alpha: l.alpha, look: looks[i] })),
            fill,
            at
        )
        for (const id of this.videos.takeChanged()) this.host.link?.setClock(id, this.videos.now(id), false)
        // the window's page may have been loaded since
        if (entry.shown) this.tellWindow(entry)
        OutputLifecycle.updateRenderBackground(outputId)
    }

    static text(outputId: string, texture: { release: () => void }, handle: Buffer | null, width: number, height: number) {
        const entry = this.outputs.get(outputId)
        if (!entry || !handle || !this.host.link) return texture.release()
        const size = `${width}x${height}`
        if (size !== entry.textSize) logEngine(`text picture of ${outputId}: ${size}`)
        entry.textSize = size
        this.host.link.sendText(outputId, texture, handle.readBigUInt64LE().toString(16), width, height)
    }

    /** the page that draws the text is complete; without a background video it says nothing about one, and the engine waits for a word */
    static pageLoaded(outputId: string) {
        const entry = this.outputs.get(outputId)
        if (!entry || entry.sceneKnown) return
        setTimeout(() => {
            if (this.outputs.get(outputId) === entry && !entry.sceneKnown) this.scene(outputId, [], [0, 0, 0], 0)
        }, SCENE_WITHIN_MS)
    }

    /** back to the normal output window; staysVisible: the engine leaves only when that window has a picture; closing: nobody needs its page any more */
    static stop(outputId: string, { staysVisible = false, closing = false } = {}) {
        if (!engineProgram()) return
        this.newRequest(outputId)
        if (!staysVisible) {
            this.refusals.forget(outputId)
            this.bounds.delete(outputId)
        }
        // a hidden one stays as long as there is a screen, whatever is switched on or off
        if (this.outputs.get(outputId)?.display === null && !closing && this.canServe(outputId)) return
        this.leave(outputId, { staysVisible, closing })
    }

    /** maybe to another screen */
    static moved(outputId: string, bounds: Rectangle) {
        if (!this.display(outputId)) return
        this.stop(outputId)
        this.start(outputId, bounds)
    }

    private static refuse(outputId: string) {
        logEngine(`output ${outputId} stays with its window`)
        this.refusals.output(outputId)
        this.newRequest(outputId)
        this.leave(outputId)
    }

    /** reason: from the engine, or empty when it is known already */
    private static refuseVideo(outputId: string, file: string, reason = "") {
        logEngine(`output ${outputId} goes back to its window for a video`)
        this.refusals.video(outputId, file, reason)
        this.newRequest(outputId)
        this.leave(outputId, { staysVisible: true })
        this.returning ??= setInterval(() => this.comeBack(), COME_BACK_EVERY_MS)
    }

    // the video has gone that the engine could not play
    private static comeBack() {
        for (const id of this.refusals.free()) {
            logEngine(`output ${id} can go to the engine again`)
            const bounds = this.bounds.get(id)
            if (bounds) this.start(id, bounds)
            else this.shareOut()
        }
        if (this.refusals.waiting || !this.returning) return
        clearInterval(this.returning)
        this.returning = null
    }

    private static leave(outputId: string, { staysVisible = false, closing = false } = {}) {
        const entry = this.outputs.get(outputId)
        if (!entry) return
        const showsVideo = entry.files.length > 0
        const hidden = !entry.display
        const ready = staysVisible && !hidden && entry.shown && showsVideo ? new Promise<void>((resolve) => this.windowReady.set(outputId, resolve)) : undefined
        this.outputs.delete(outputId)
        const gone = this.host.remove(outputId, ready).then(() => {
            if (this.stopping.get(outputId) === gone) this.stopping.delete(outputId)
        })
        this.stopping.set(outputId, gone)
        this.notShown(entry)
        this.videos.remove(outputId)
        this.pictures.setVideos(outputId, [])
        if (!this.outputs.size && this.alive) {
            clearInterval(this.alive)
            this.alive = null
        }
        this.lead()
        this.updateStreams()
        if (!hidden) {
            OutputLifecycle.destroyCaptureSurface(outputId)
            if (!closing) OutputLifecycle.engineLeft(outputId, showsVideo)
            // none of them stays without a screen
            this.shareOut()
        } else if (!closing && !this.sourceOf(outputId)) {
            // its receivers keep the last picture until its page has its own video
            MediaLayers.refresh(outputId)
            OutputLifecycle.updateRenderBackground(outputId)
            OutputLifecycle.handover.hold(outputId, () => MediaLayers.complete(outputId))
        }
    }

    /** FreeShow's playing states, also while no engine runs, for the next one */
    static playing(states: any) {
        if (!engineProgram()) return
        this.refusals.update(states)
        const { news, split } = this.videos.update(states)
        const link = this.host.link
        if (!link) return
        for (const id of split) link.setNumbers(id, this.videos.numbers(id))
        for (const { id, send, ...clock } of news) if (send !== "keep") link.setClock(id, clock, send === "jump")
    }

    /** opacities during a fade, read by the page at every refresh */
    static alpha(outputId: string, at: number, values: [number, number][]) {
        this.host.link?.setAlpha(outputId, at, values)
    }

    // only to the page that draws the text: the window behind has no media layers
    private static tick(outputId: string, slot: number) {
        const output = OutputHelper.getOutput(outputId)
        const page = this.display(outputId) ? output?.captureWindow : output?.window
        if (page && !page.isDestroyed()) page.webContents.send(OUTPUT, { channel: "MEDIA_TICK", data: { outputId, slot } })
    }
}
