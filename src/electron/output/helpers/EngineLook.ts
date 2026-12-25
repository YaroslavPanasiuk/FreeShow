import type { MediaStyle } from "../../../types/Main"

// FreeShow's settings for a video in the words of the native output engine. No Electron in here, so it can be tested on its own.

/** only what differs from a plain video; behind: blur and opacity of the copy in the bars; at: 0 shows the start of a cut picture, 1 its end */
export type EngineLook = { fit?: "cover" | "fill" | "blur"; flip?: [boolean, boolean]; at?: number; behind?: [number, number]; filter?: [string, number][] }
/** seconds in the file; to: 0 for its end; soft: the end fades into the start for so long */
export type EngineCourse = { speed: number; from: number; to: number; soft: number }

const FILTERS = ["hue-rotate", "invert", "grayscale", "sepia", "brightness", "contrast", "saturate", "opacity", "blur"]
const MOST_FILTERS = 12 // the engine takes no more

/** pixels: of the output for one of the page; around: CSS filters of what the video is in */
export function engineLook(style: MediaStyle | undefined, pixels: number, around = ""): { look: EngineLook; unknown: string[] } {
    const { fit, fitOptions, flipped, flippedY, blend, filter } = style || {}
    const look: EngineLook = {}
    const filters: [string, number][] = []
    const unknown: string[] = []

    for (const [, name, text] of `${filter || ""} ${around}`.matchAll(/([a-z-]+)\(([^)]*)\)/g)) {
        const value = parseFloat(text) / (text.trim().endsWith("%") ? 100 : 1)
        const possible = FILTERS.includes(name) && Number.isFinite(value) && (value >= 0 || name === "hue-rotate") && filters.length < MOST_FILTERS
        if (possible) filters.push([name, name === "blur" ? value * pixels : value])
        else unknown.push(name)
    }
    if (blend && blend !== "normal") unknown.push(`blend ${blend}`)

    if (fit === "cover" || fit === "fill" || fit === "blur") look.fit = fit
    else if (fit && fit !== "contain") unknown.push(`fit ${fit}`)
    if (flipped || flippedY) look.flip = [!!flipped, !!flippedY]
    if (fit === "cover" && fitOptions?.fitPosition === "0% 0%") look.at = 0
    if (fit === "cover" && fitOptions?.fitPosition === "100% 100%") look.at = 1
    // the same defaults as Video.svelte
    if (fit === "blur") look.behind = [(fitOptions?.blurAmount ?? 6) * pixels, fitOptions?.blurOpacity || 0.3]
    if (filters.length) look.filter = filters
    return { look, unknown }
}

export function engineCourse(style: MediaStyle | undefined): EngineCourse {
    const seconds = (value: unknown) => Math.max(0, Number(value) || 0)
    const from = seconds(style?.fromTime)
    const to = seconds(style?.toTime)
    // the limits of clampPlaybackRate in videoSync.ts
    return { speed: Math.min(16, Math.max(0.1, Number(style?.speed) || 1)), from, to: to > from ? to : 0, soft: seconds(style?.softLoop) }
}
