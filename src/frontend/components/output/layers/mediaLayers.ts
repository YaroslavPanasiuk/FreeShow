import { writable } from "svelte/store"
import { OUTPUT } from "../../../../types/Channels"
import type { MediaStyle } from "../../../../types/Main"
import { receive, send } from "../../../utils/request"
import { fadeOf, isFadeOut, LateFade } from "./lateFade"

// Reports the background videos the capture worker composites under a page: sources, order and opacity.

/** set by main for a page whose pixels are composited by the capture worker */
export const mediaLayersEnabled = writable(false)
/** outputs showing at least one media layer (their page paints transparent) */
export const mediaLayered = writable<{ [outputId: string]: boolean }>({})
/** the color the worker fills behind the video */
export const mediaFill = writable<{ [outputId: string]: string }>({})

// clock: playback start time (now minus currentTime); only outputs in step share a decode
// id: the same file can be shown twice during a fade
export type MediaSlot = { id: number; el: HTMLElement; outputId: string; path: string; mediaStyle: MediaStyle; startAt: number; clock: number | null; leaving: boolean; onTick: () => void; onAgain: () => void; shown?: boolean; fade?: LateFade; newStyle?: MediaStyle; watcher?: MutationObserver }

const slots = new Set<MediaSlot>()
const lastSent: { [outputId: string]: string } = {}
let fills: { [outputId: string]: string } = {}
mediaFill.subscribe((f) => (fills = f))
let listening = false

// a page loaded again must not use the numbers of the last one
let lastId = (Math.floor(Date.now() / 1000) % 1e6) * 1000
export const nextSlotId = () => ++lastId

// The native engine draws the videos, so it needs their opacity at every refresh while something fades.
let byEngine = false
const FOLLOW_MS = 300
let followUntil = 0
let following = false
let lastAlphas = ""
let lastAround = ""
function followFades() {
    if (!byEngine || !slots.size) return
    followUntil = performance.now() + FOLLOW_MS
    if (following) return
    following = true
    requestAnimationFrame(readFades)
}
function readFades() {
    const outputs: { [outputId: string]: [number, number][] } = {}
    const at = pageTime()
    for (const s of slots) if (s.el.isConnected) (outputs[s.outputId] ||= []).push([s.id, Math.round(alphaOf(s, at) * 10000) / 10000])
    for (const [outputId, values] of Object.entries(outputs)) send(OUTPUT, ["MEDIA_ALPHA"], { outputId, at, values })
    // the filter of a slide changes slowly
    const around = JSON.stringify([...slots].map((s) => [s.id, aroundOf(s.el)]))
    if (around !== lastAround) {
        lastAround = around
        followUntil = performance.now() + FOLLOW_MS
        for (const outputId of Object.keys(outputs)) report(outputId)
    }
    const alphas = JSON.stringify(outputs)
    if (alphas !== lastAlphas) followUntil = performance.now() + FOLLOW_MS
    lastAlphas = alphas
    following = slots.size > 0 && performance.now() < followUntil
    if (following) requestAnimationFrame(readFades)
}
for (const type of ["animationstart", "transitionrun"]) document.addEventListener(type, followFades, true)
document.addEventListener(
    "animationstart",
    (e) => {
        const target = e.target as Element
        const inside = [...slots].filter((s) => target.contains(s.el))
        const started = inside.length ? fadeOf(target, (e as AnimationEvent).animationName) : null
        if (!started) return
        for (const s of inside) {
            if (isFadeOut(started.curve)) s.fade?.leave(started.curve[0].opacity)
            else if (!s.shown) s.fade = new LateFade(started.curve, started.duration)
            else {
                // called back while it was fading out: its picture is there already, and nothing else tells the background so
                s.fade?.back()
                s.onAgain()
            }
        }
    },
    true
)

/** the CSS filters of what the slot is in, the nearest first */
function aroundOf(el: HTMLElement) {
    const filters: string[] = []
    for (let node = el.parentElement; node; node = node.parentElement) {
        const filter = getComputedStyle(node).filter
        if (filter && filter !== "none") filters.push(filter)
    }
    return filters.join(" ")
}

/** the opacity the engine should show */
function alphaOf(s: MediaSlot, at: number) {
    const current = opacityOf(s.el)
    return byEngine && s.fade ? s.fade.value(at, current) : current
}

/** the moment the page's fades are drawn for, in ms */
function pageTime() {
    return performance.timeOrigin + Number(document.timeline.currentTime ?? performance.now())
}

function listen() {
    if (listening) return
    listening = true
    receive(
        OUTPUT,
        {
            MEDIA_LAYER_ENABLED: (enabled: boolean) => mediaLayersEnabled.set(!!enabled),
            // slot: from the native engine, once per video when its first frame is on screen
            MEDIA_TICK: (data: { outputId: string; slot?: number }) => {
                byEngine = data.slot !== undefined
                for (const s of slots) {
                    if (s.outputId !== data.outputId || (byEngine && data.slot !== s.id)) continue
                    if (byEngine) s.fade?.start(pageTime())
                    s.shown = byEngine
                    s.onTick()
                }
                followFades()
                report(data.outputId)
            }
        },
        "MEDIA_LAYERS"
    )
}
listen()

export function addMediaSlot(slot: MediaSlot) {
    slots.add(slot)
    // a filter can also change at once, without an event
    slot.watcher = new MutationObserver(followFades)
    for (let node = slot.el.parentElement; node; node = node.parentElement) slot.watcher.observe(node, { attributes: true, attributeFilter: ["style"] })
    mediaLayered.update((a) => ({ ...a, [slot.outputId]: true }))
    report(slot.outputId)
}

/** The settings were changed while the video is shown. Only the native engine can take them over without starting the video again. */
export function restyleMediaSlot(slot: MediaSlot, mediaStyle: MediaStyle) {
    slot.newStyle = mediaStyle
    if (byEngine) report(slot.outputId)
}

export function removeMediaSlot(slot: MediaSlot) {
    slot.watcher?.disconnect()
    slots.delete(slot)
    if (![...slots].some((s) => s.outputId === slot.outputId)) mediaLayered.update((a) => ({ ...a, [slot.outputId]: false }))
    report(slot.outputId)
}

// product of every ancestor's opacity, so any fade is reproduced exactly
function opacityOf(el: HTMLElement) {
    let alpha = 1
    for (let node: HTMLElement | null = el; node; node = node.parentElement) alpha *= parseFloat(getComputedStyle(node).opacity || "1")
    return alpha
}

function toRgb(color: string): [number, number, number] {
    const ctx = document.createElement("canvas").getContext("2d")
    if (!ctx) return [0, 0, 0]
    ctx.fillStyle = "#000"
    ctx.fillStyle = color
    const hex = String(ctx.fillStyle)
    const m = hex.match(/^#([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/i)
    return m ? [parseInt(m[1], 16), parseInt(m[2], 16), parseInt(m[3], 16)] : [0, 0, 0]
}

/** sends this output's layers bottom to top when they changed */
export function report(outputId: string) {
    const ordered = [...slots].filter((s) => s.outputId === outputId && s.el.isConnected).sort((a, b) => (a.el.compareDocumentPosition(b.el) & Node.DOCUMENT_POSITION_FOLLOWING ? -1 : 1))
    const at = pageTime()
    // layers at opacity 0 are reported too, so a source exists before it fades in
    const layers = ordered.map((s) => ({ id: s.id, path: s.path, mediaStyle: (byEngine && s.newStyle) || s.mediaStyle, startAt: s.startAt, clock: s.clock, leaving: s.leaving, ...(byEngine ? { around: aroundOf(s.el) } : {}), alpha: Math.round(alphaOf(s, at) * 1000) / 1000 }))
    const fill = toRgb(fills[outputId] || "black")
    const message = JSON.stringify({ layers, fill })
    if (lastSent[outputId] === message) return
    lastSent[outputId] = message
    send(OUTPUT, ["MEDIA_LAYERS"], { outputId, layers, fill, at })
}
