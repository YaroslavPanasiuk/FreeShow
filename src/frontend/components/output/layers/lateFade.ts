// The page starts to fade a video in when it opens the file, but the native engine has its first picture 0.1 to 0.3 s later.
// This runs the same curve from that moment on, or a short fade would be over before there is anything to see.

export type Curve = { offset: number; opacity: number }[]

const SUDDEN = 0.2

export class LateFade {
    private from: number | null = null
    private last = 0
    private leftAt: number | null = null
    private backFrom: number | null = null
    private waited = false

    constructor(
        private curve: Curve,
        private duration: number
    ) {}

    /** the first picture is on screen; at: the page's time in ms */
    start(at: number) {
        if (this.from === null) this.from = at
    }

    /** the page begins to fade it out, maybe before it is all the way in; from: the opacity it starts at in the page */
    leave(from = 1) {
        this.leftAt = this.last / (from || 1)
        this.waited = false
    }

    /** the page fades it in again, from nothing, before it was gone */
    back() {
        this.backFrom = this.last
        this.leftAt = null
        this.waited = false
    }

    /** current: the opacity in the page */
    value(at: number, current: number) {
        if (this.leftAt !== null) {
            // called back: the page starts again from nothing one picture before it says so
            const next = current * this.leftAt
            if (this.last - next > SUDDEN && !this.waited) {
                this.waited = true
                return this.last
            }
            return (this.last = next)
        }
        if (this.backFrom !== null) return (this.last = this.backFrom + (1 - this.backFrom) * current)
        if (this.from === null) return (this.last = 0)

        const part = this.duration > 0 ? (at - this.from) / this.duration : 1
        if (part >= 1) {
            this.last = 1
            return current
        }
        return (this.last = this.read(Math.max(0, part)))
    }

    private read(part: number) {
        const next = this.curve.findIndex((k) => k.offset >= part)
        if (next <= 0) return this.curve[next < 0 ? this.curve.length - 1 : 0]?.opacity ?? 1
        const a = this.curve[next - 1]
        const b = this.curve[next]
        return a.opacity + ((b.opacity - a.opacity) * (part - a.offset)) / (b.offset - a.offset || 1)
    }
}

export const isFadeOut = (curve: Curve) => curve[curve.length - 1].opacity < curve[0].opacity

/** this fade on this element, as Svelte wrote it; an interrupted one can still be there beside it */
export function fadeOf(element: Element, name: string): { curve: Curve; duration: number } | null {
    for (const animation of element.getAnimations()) {
        if ((animation as CSSAnimation).animationName !== name) continue
        const effect = animation.effect as KeyframeEffect | null
        const curve = (effect?.getKeyframes() || []).filter((k) => k.opacity !== undefined && k.opacity !== null).map((k) => ({ offset: k.computedOffset, opacity: Number(k.opacity) }))
        const duration = Number(effect?.getTiming().duration)
        if (curve.length > 1 && duration > 0) return { curve, duration }
    }
    return null
}
