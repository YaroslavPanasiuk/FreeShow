import { writable } from "svelte/store"
import { OUTPUT } from "../../../../types/Channels"
import type { MediaStyle } from "../../../../types/Main"
import { receive, send } from "../../../utils/request"

// Reports the background videos the capture worker composites under a page: sources, order and opacity.

/** set by main for a page whose pixels are composited by the capture worker */
export const mediaLayersEnabled = writable(false)
/** outputs showing at least one media layer (their page paints transparent) */
export const mediaLayered = writable<{ [outputId: string]: boolean }>({})
/** the color the worker fills behind the video */
export const mediaFill = writable<{ [outputId: string]: string }>({})

// clock: playback start time (now minus currentTime); only outputs in step share a decode
// id: the same file can be shown twice during a fade
export type MediaSlot = { id: number; el: HTMLElement; outputId: string; path: string; mediaStyle: MediaStyle; startAt: number; clock: number | null; leaving: boolean; onTick: () => void }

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
function followFades() {
    if (!byEngine || !slots.size) return
    followUntil = performance.now() + FOLLOW_MS
    if (following) return
    following = true
    requestAnimationFrame(readFades)
}
function readFades() {
    const outputs: { [outputId: string]: [number, number][] } = {}
    for (const s of slots) if (s.el.isConnected) (outputs[s.outputId] ||= []).push([s.id, Math.round(opacityOf(s.el) * 10000) / 10000])
    const at = pageTime()
    for (const [outputId, values] of Object.entries(outputs)) send(OUTPUT, ["MEDIA_ALPHA"], { outputId, at, values })
    const alphas = JSON.stringify(outputs)
    if (alphas !== lastAlphas) followUntil = performance.now() + FOLLOW_MS
    lastAlphas = alphas
    following = slots.size > 0 && performance.now() < followUntil
    if (following) requestAnimationFrame(readFades)
}
for (const type of ["animationstart", "transitionrun"]) document.addEventListener(type, followFades, true)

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
                for (const s of slots) if (s.outputId === data.outputId && (data.slot === undefined || data.slot === s.id)) s.onTick()
                byEngine = data.slot !== undefined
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
    mediaLayered.update((a) => ({ ...a, [slot.outputId]: true }))
    report(slot.outputId)
}

export function removeMediaSlot(slot: MediaSlot) {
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
    // layers at opacity 0 are reported too, so a source exists before it fades in
    const layers = ordered.map((s) => ({ id: s.id, path: s.path, mediaStyle: s.mediaStyle, startAt: s.startAt, clock: s.clock, leaving: s.leaving, alpha: Math.round(opacityOf(s.el) * 1000) / 1000 }))
    const fill = toRgb(fills[outputId] || "black")
    const message = JSON.stringify({ layers, fill })
    if (lastSent[outputId] === message) return
    lastSent[outputId] = message
    send(OUTPUT, ["MEDIA_LAYERS"], { outputId, layers, fill, at: pageTime() })
}
