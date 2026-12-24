// Where FreeShow is in each background video. The native output engine keeps its own even pace; it only has to hear about
// pauses, jumps and the loop, and about the time while a video is heard. No Electron in here, so it can be tested on its own.

/** time: seconds in the file at the moment of asking */
export type LayerClock = { time: number; paused: boolean; loop: boolean; sound: boolean }
export type ClockLayer = { id: number; path: string; startAt?: number; mediaStyle?: any; leaving?: boolean }
/** jump: go to this time; tell: something else changed; keep: nothing to send */
export type ClockNews = LayerClock & { id: number; send: "jump" | "tell" | "keep" }

type Entry = LayerClock & { path: string; leaving?: boolean; at: number; duration: number; told: number }

// the page sends its states in steps, and a loop takes a little longer than the film
const JUMP_AHEAD = 0.5
const JUMP_BACK = 0.3
const JUMP_PAUSED = 0.05
const TELL_EVERY_MS = 1000

export class EngineClock {
    private states: any = {}
    private entries = new Map<number, Entry>()

    constructor(private outputId: string) {}

    /** the layers shown from now on; adds the time to each */
    layers<T extends ClockLayer>(layers: T[], now = Date.now()): { id: number; path: string; time: number; paused: boolean; loop: boolean; sound: boolean }[] {
        for (const id of [...this.entries.keys()]) if (!layers.some((l) => l.id === id)) this.entries.delete(id)
        return layers.map((l) => {
            if (!this.entries.has(l.id)) {
                const startAt = Math.max(Number(l.startAt) || 0, Number(l.mediaStyle?.fromTime) || 0)
                this.entries.set(l.id, this.read(l.path, now) || { path: l.path, time: startAt, at: now, duration: 0, paused: false, loop: true, sound: false, told: now })
            }
            // it fades out: FreeShow stops its sound, but the picture runs on
            this.entries.get(l.id)!.leaving = !!l.leaving
            return { id: l.id, path: l.path, ...this.now(l.id, now) }
        })
    }

    /** FreeShow's playing states changed */
    update(states: any, now = Date.now()): ClockNews[] {
        this.states = states || {}
        const news: ClockNews[] = []
        for (const [id, last] of this.entries) {
            if (last.leaving) continue
            // the same file twice: the older one is on its way out
            if ([...this.entries].some(([other, e]) => other > id && e.path === last.path)) continue
            const next = this.read(last.path, now)
            if (!next) continue
            let off = next.time - this.timeOf(last, now)
            if (last.loop && next.duration) off -= Math.round(off / next.duration) * next.duration
            const jump = next.paused && last.paused ? Math.abs(off) > JUMP_PAUSED : off > JUMP_AHEAD || off < -JUMP_BACK
            const changed = next.paused !== last.paused || next.loop !== last.loop || next.sound !== last.sound
            const due = next.sound && !next.paused && now - last.told >= TELL_EVERY_MS
            const send = jump ? "jump" : changed || due ? "tell" : "keep"
            next.told = send === "keep" ? last.told : now
            // small steps in a paused video must add up
            if (send === "keep" && next.paused) next.time = last.time
            this.entries.set(id, next)
            news.push({ id, ...this.now(id, now), send })
        }
        return news
    }

    now(id: number, now = Date.now()): LayerClock {
        const e = this.entries.get(id)
        if (!e) return { time: 0, paused: false, loop: true, sound: false }
        return { time: this.timeOf(e, now), paused: e.paused, loop: e.loop, sound: e.sound }
    }

    private timeOf(e: Entry, now: number) {
        const time = e.time + (e.paused ? 0 : Math.max(0, now - e.at) / 1000)
        return e.loop && e.duration ? time % e.duration : time
    }

    private read(path: string, now: number): Entry | null {
        const s = this.states[`${path}_${this.outputId}`]
        if (!s || s.isFadingOut || s.type === "item") return null
        return { path, time: Number(s.currentTime) || 0, at: s.at || now, duration: s.duration || 0, paused: !!s.paused, loop: !!s.loop, sound: !s.muted, told: now }
    }
}
