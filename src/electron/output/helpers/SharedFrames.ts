import { MessageChannelMain, type BrowserWindow, type WebContents } from "electron"
import { OutputHelper } from "../OutputHelper"
import { Engine } from "./Engine"
import type { EnginePictures } from "./EnginePictures"
import { MediaLayers } from "./MediaLayers"
import { OutputPresenter } from "./OutputPresenter"

const CHANNEL = "SHARED_FRAMES_PORT"

// a window that plays videos of an output, and the output id its page plays them under
type Player = { window: BrowserWindow; outputId: string }

// Connects a preview or stage display with the windows that play the output's videos, so it need not decode them again.
// The pictures go directly between the pages (sharedFramesSource.ts -> sharedFramesClient.ts).
export class SharedFrames {
    private static readonly enabled = process.env.FS_SHARED_FRAMES !== "0"

    // receiving page id -> the outputs it asked for
    private static readonly receivers = new Map<number, { page: WebContents; outputs: Set<string> }>()
    // receiving page, output and playing page -> ends their link
    private static readonly links = new Map<string, () => void>()

    static connect(page: WebContents, outputId: string) {
        if (!this.receivers.has(page.id)) {
            const { id } = page
            this.receivers.set(id, { page, outputs: new Set() })
            page.once("destroyed", () => {
                this.receivers.delete(id)
                for (const [linkId, end] of [...this.links]) if (linkId.startsWith(`${id}|`)) end()
            })
        }
        this.receivers.get(page.id)!.outputs.add(outputId)
        this.sync(page, outputId, true)
    }

    /** the windows that play this output's videos changed */
    static refresh(outputId: string) {
        for (const { page, outputs } of this.receivers.values()) if (outputs.has(outputId)) this.sync(page, outputId, false)
    }

    private static sync(page: WebContents, outputId: string, renew: boolean) {
        if (page.isDestroyed()) return
        const prefix = `${page.id}|${outputId}|`
        const engine = this.enabled ? Engine.picturesOf(outputId) : null
        const engineLink = prefix + "engine"
        if (engine && (renew || !this.links.has(engineLink))) this.linkEngine(engineLink, page, outputId, engine)
        const players = new Map(
            (engine ? [] : this.getPlayers(outputId))
                .filter((p) => p.window.webContents !== page)
                .map((p) => [prefix + p.window.webContents.id, p])
        )
        // new ones first: without any the page plays the file itself
        for (const [linkId, player] of players) if (renew || !this.links.has(linkId)) this.link(linkId, page, outputId, player)
        for (const [linkId, end] of [...this.links]) if (linkId.startsWith(prefix) && !players.has(linkId) && !(engine && linkId === engineLink)) end()
        // answered without a port: the page plays the file itself
        if (!players.size && !engine) page.postMessage(CHANNEL, { outputId, role: "receiver" })
    }

    private static link(linkId: string, page: WebContents, outputId: string, player: Player) {
        const { window } = player
        const source = window.webContents
        const { port1, port2 } = new MessageChannelMain()
        source.postMessage(CHANNEL, { linkId, outputId: player.outputId, role: "source" }, [port1])
        page.postMessage(CHANNEL, { linkId, outputId, role: "receiver" }, [port2])
        // both pages replace a link with the same id
        if (this.links.has(linkId)) return

        const end = () => {
            this.links.delete(linkId)
            window.removeListener("hide", end)
            window.removeListener("closed", end)
            if (!source.isDestroyed()) source.postMessage(CHANNEL, { linkId, outputId: player.outputId, role: "source" })
            if (!page.isDestroyed()) page.postMessage(CHANNEL, { linkId, outputId, role: "receiver" })
        }
        // Chromium slows a hidden window down to about a frame a second
        window.on("hide", end)
        window.on("closed", end)
        this.links.set(linkId, end)
    }

    /** the native engine shows the output: its pictures come through this process */
    private static linkEngine(linkId: string, page: WebContents, outputId: string, pictures: EnginePictures) {
        this.links.get(linkId)?.()
        const { port1, port2 } = new MessageChannelMain()
        const receive = pictures.add(linkId, (message) => port1.postMessage(message))
        port1.on("message", (e) => receive(e.data))
        port1.start()
        page.postMessage(CHANNEL, { linkId, outputId, role: "receiver" }, [port2])
        this.links.set(linkId, () => {
            this.links.delete(linkId)
            pictures.remove(linkId)
            port1.close()
            if (!page.isDestroyed()) page.postMessage(CHANNEL, { linkId, outputId, role: "receiver" })
        })
    }

    /** newest last */
    private static getPlayers(outputId: string): Player[] {
        if (!this.enabled) return []
        const output = OutputHelper.getOutput(outputId)
        // a captured output's own window plays no video: the capture window does, or a media window per file
        const window: BrowserWindow | undefined = OutputPresenter.isPresenting(outputId) ? output?.captureWindow : output?.window?.isDestroyed() === false && output.window.isVisible() ? output.window : undefined
        const own = window && !window.isDestroyed() ? [{ window, outputId }] : []
        return [...own, ...MediaLayers.playersOf(outputId)]
    }
}
