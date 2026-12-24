// Which video runs on which output, and where FreeShow is in it. Outputs that show the same video at the same place share a number,
// and the native output engine decodes every number once. It keeps its own even pace; it only has to hear about pauses, jumps and
// the loop, and about the time while a video is heard. No Electron in here, so it can be tested on its own.

/** time: seconds in the file at the moment of asking */
export type VideoClock = { time: number; paused: boolean; loop: boolean; sound: boolean }
export type VideoLayer = { id: number; path: string; startAt?: number; mediaStyle?: any; leaving?: boolean }
/** jump: go to this time; tell: something else changed; keep: nothing to send */
export type VideoNews = VideoClock & { id: number; send: "jump" | "tell" | "keep" }

type Place = VideoClock & { at: number; duration: number }
type Shown = { output: string; layer: number; path: string; video: number; leaving: boolean }

// the page sends its states in steps, and a loop takes a little longer than the film
const JUMP_AHEAD = 0.5
const JUMP_BACK = 0.3
const JUMP_PAUSED = 0.05
const TELL_EVERY_MS = 1000
// as MediaLayers decides; the drift videoSync.ts tolerates before it seeks
const SAME_PLACE = 0.8

export class EngineVideos {
    private states: any = {}
    private places = new Map<number, Place & { path: string; told: number }>()
    private shown: Shown[] = []
    private last = 0

    get count() {
        return this.places.size
    }

    /** what this output shows from now on, each layer with the number of its video */
    layers<T extends VideoLayer>(output: string, layers: T[], now = Date.now()): (T & { video: number })[] {
        const before = this.shown.filter((s) => s.output === output)
        this.shown = this.shown.filter((s) => s.output !== output)
        const kept = layers.map((l) => before.find((s) => s.layer === l.id && s.path === l.path))
        const numbers = layers.map((l, i) => {
            if (kept[i]) return kept[i]!.video
            const startAt = Math.max(Number(l.startAt) || 0, Number(l.mediaStyle?.fromTime) || 0)
            const place = this.read(l.path, output, now) || { time: startAt, at: now, duration: 0, paused: false, loop: true, sound: false }
            // the same file twice on one output: the older one is on its way out and keeps its own pace
            return this.numberAt(l.path, place, now, new Set(kept.map((k) => k?.video)))
        })
        // it fades out: FreeShow stops its sound, but the picture runs on
        this.shown.push(...layers.map((l, i) => ({ output, layer: l.id, path: l.path, video: numbers[i], leaving: !!l.leaving })))
        this.clean()
        return layers.map((l, i) => ({ ...l, video: numbers[i] }))
    }

    /** this output shows nothing any more */
    remove(output: string) {
        this.shown = this.shown.filter((s) => s.output !== output)
        this.clean()
    }

    /** the number for each layer of this output */
    numbers(output: string) {
        return new Map(this.shown.filter((s) => s.output === output).map((s) => [s.layer, s.video]))
    }

    /** the outputs with this video */
    showing(video: number) {
        return [...new Set(this.shown.filter((s) => s.video === video).map((s) => s.output))]
    }

    /** FreeShow's playing states changed; split: the outputs with a new number, because they go their own way now */
    update(states: any, now = Date.now()): { news: VideoNews[]; split: string[] } {
        this.states = states || {}
        const news: VideoNews[] = []
        const split = new Set<string>()
        for (const [id, place] of [...this.places]) {
            const groups: { place: Place; shown: Shown[] }[] = []
            for (const s of this.shown) {
                if (s.video !== id || s.leaving) continue
                // the same file twice on one output: only the newer one is meant
                if (this.shown.some((o) => o.output === s.output && o.path === s.path && o.layer > s.layer)) continue
                const own = this.read(s.path, s.output, now)
                if (!own) continue
                const group = groups.find((g) => this.together(g.place, own, now))
                if (!group) groups.push({ place: own, shown: [s] })
                else {
                    group.shown.push(s)
                    // the one that is heard gives the time
                    if (own.sound && !group.place.sound) group.place = own
                }
            }
            if (!groups.length) continue
            // the number stays with those that change least
            const change = (p: Place) => (p.paused !== place.paused ? 2000 : 0) + (p.loop !== place.loop ? 1000 : 0) + Math.abs(this.off(p, place, now))
            groups.sort((a, b) => change(a.place) - change(b.place))
            for (const { place: own, shown } of groups.slice(1)) {
                const number = this.numberAt(place.path, own, now, this.numbersBeside(id))
                for (const s of shown) {
                    s.video = number
                    split.add(s.output)
                }
            }

            const next = groups[0].place
            const off = this.off(next, place, now)
            const jump = next.paused && place.paused ? Math.abs(off) > JUMP_PAUSED : off > JUMP_AHEAD || off < -JUMP_BACK
            const changed = next.paused !== place.paused || next.loop !== place.loop || next.sound !== place.sound
            const due = next.sound && !next.paused && now - place.told >= TELL_EVERY_MS
            // it has come to where another number is already
            const same = jump || next.paused !== place.paused || next.loop !== place.loop ? this.find(place.path, next, now, this.numbersBeside(id)) : undefined
            if (same !== undefined) {
                for (const s of this.shown) if (s.video === id) (s.video = same), split.add(s.output)
                continue
            }
            const send = jump ? "jump" : changed || due ? "tell" : "keep"
            // small steps in a paused video must add up
            const time = send === "keep" && next.paused ? place.time : next.time
            this.places.set(id, { ...next, time, path: place.path, told: send === "keep" ? place.told : now })
            news.push({ id, ...this.now(id, now), send })
        }
        this.clean()
        return { news, split: [...split] }
    }

    now(video: number, now = Date.now()): VideoClock {
        const p = this.places.get(video)
        if (!p) return { time: 0, paused: false, loop: true, sound: false }
        return { time: this.timeOf(p, now), paused: p.paused, loop: p.loop, sound: p.sound }
    }

    /** a video that runs at this place already, or a new one */
    private numberAt(path: string, place: Place, now: number, not: Set<number | undefined>): number {
        const same = this.find(path, place, now, not)
        if (same !== undefined) return same
        const id = ++this.last
        this.places.set(id, { ...place, path, told: now })
        return id
    }

    private find(path: string, place: Place, now: number, not: Set<number | undefined>) {
        return [...this.places].find(([id, other]) => other.path === path && !not.has(id) && this.together(other, place, now))?.[0]
    }

    /** the numbers on the outputs that show this one, and itself */
    private numbersBeside(video: number) {
        const outputs = this.showing(video)
        return new Set<number | undefined>(this.shown.filter((s) => outputs.includes(s.output)).map((s) => s.video))
    }

    private together(a: Place, b: Place, now: number) {
        if (a.paused !== b.paused || a.loop !== b.loop) return false
        return Math.abs(this.off(a, b, now)) < (a.paused ? JUMP_PAUSED : SAME_PLACE)
    }

    /** how far a is ahead of b; around the end of a loop the shorter way counts */
    private off(a: Place, b: Place, now: number) {
        const off = this.timeOf(a, now) - this.timeOf(b, now)
        const duration = a.duration || b.duration
        return a.loop && b.loop && duration ? off - Math.round(off / duration) * duration : off
    }

    private timeOf(p: Place, now: number) {
        const time = p.time + (p.paused ? 0 : Math.max(0, now - p.at) / 1000)
        return p.loop && p.duration ? time % p.duration : time
    }

    private read(path: string, output: string, now: number): Place | null {
        const s = this.states[`${path}_${output}`]
        if (!s || s.isFadingOut || s.type === "item") return null
        return { time: Number(s.currentTime) || 0, at: s.at || now, duration: s.duration || 0, paused: !!s.paused, loop: !!s.loop, sound: !s.muted }
    }

    private clean() {
        for (const id of [...this.places.keys()]) if (!this.shown.some((s) => s.video === id)) this.places.delete(id)
    }
}
