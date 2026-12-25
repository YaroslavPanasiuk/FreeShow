// Which video runs on which output, and where FreeShow is in it. Outputs that show the same video at the same place share a number,
// and the native output engine decodes every number once. It keeps its own even pace; it only has to hear about pauses, jumps and
// the loop, and about the time while a video is heard. No Electron in here, so it can be tested on its own.

import { engineCourse, type EngineCourse } from "./EngineLook"

/** time: seconds in the file at the moment of asking */
export type VideoClock = { time: number; paused: boolean; loop: boolean; sound: boolean } & EngineCourse
export type VideoLayer = { id: number; path: string; startAt?: number; mediaStyle?: any; leaving?: boolean; around?: string }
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

const courseOf = ({ speed, from, to, soft }: EngineCourse): EngineCourse => ({ speed, from, to, soft })
const sameCourse = (a: EngineCourse, b: EngineCourse) => a.speed === b.speed && a.from === b.from && a.to === b.to && a.soft === b.soft

/** a loop ends at "end" and goes on at "start": with a soft loop the first seconds have been seen by then */
function round({ duration, from, to, soft }: Place) {
    const end = to && (!duration || to < duration) ? to : duration
    const first = from < end ? from : 0
    const start = first + Math.min(soft, (end - first) / 2)
    return { start, end, length: end - start }
}

export class EngineVideos {
    private states: any = {}
    private places = new Map<number, Place & { path: string; told: number }>()
    private shown: Shown[] = []
    private last = 0
    private changed = new Set<number>()

    get count() {
        return this.places.size
    }

    /** what this output shows from now on, each layer with the number of its video */
    layers<T extends VideoLayer>(output: string, layers: T[], now = Date.now()): (T & { video: number })[] {
        const before = this.shown.filter((s) => s.output === output)
        this.shown = this.shown.filter((s) => s.output !== output)
        const kept = layers.map((l) => before.find((s) => s.layer === l.id && s.path === l.path))
        const numbers = layers.map((l, i) => {
            const course = engineCourse(l.mediaStyle)
            if (kept[i]) {
                this.setCourse(kept[i]!.video, course, now)
                return kept[i]!.video
            }
            const startAt = Math.max(Number(l.startAt) || 0, Number(l.mediaStyle?.fromTime) || 0)
            const place = this.read(l.path, output, now, course) || { time: startAt, at: now, duration: 0, paused: false, loop: true, sound: false, ...course }
            // the same file twice on one output: the older one is on its way out and keeps its own pace
            return this.numberAt(l.path, place, now, new Set(kept.map((k) => k?.video)))
        })
        // it fades out: FreeShow stops its sound, but the picture runs on
        this.shown.push(...layers.map((l, i) => ({ output, layer: l.id, path: l.path, video: numbers[i], leaving: !!l.leaving })))
        this.clean()
        return layers.map((l, i) => ({ ...l, video: numbers[i] }))
    }

    /** the videos whose speed, start, end or soft loop was changed while they are shown */
    takeChanged() {
        const videos = [...this.changed].filter((id) => this.places.has(id))
        this.changed.clear()
        return videos
    }

    // the settings belong to the file, so the other outputs with this number get the same ones
    private setCourse(video: number, course: EngineCourse, now: number) {
        const place = this.places.get(video)
        if (!place || sameCourse(place, course)) return
        this.places.set(video, { ...place, time: this.timeOf(place, now), at: now, ...course })
        this.changed.add(video)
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

    pathOf(video: number) {
        return this.places.get(video)?.path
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
                const own = this.read(s.path, s.output, now, place)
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
            const off = this.off(next, place, now) / Math.max(1, place.speed)
            const jump = next.paused && place.paused ? Math.abs(off) > JUMP_PAUSED : off > JUMP_AHEAD || off < -JUMP_BACK
            const changed = next.paused !== place.paused || next.loop !== place.loop || next.sound !== place.sound
            const due = next.sound && !next.paused && now - place.told >= TELL_EVERY_MS
            // it has come to where another number is already
            const same = jump || next.paused !== place.paused || next.loop !== place.loop ? this.find(place.path, next, now, this.numbersBeside(id)) : undefined
            if (same !== undefined) {
                for (const s of this.shown) if (s.video === id) ((s.video = same), split.add(s.output))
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
        if (!p) return { time: 0, paused: false, loop: true, sound: false, ...engineCourse(undefined) }
        return { time: this.timeOf(p, now), paused: p.paused, loop: p.loop, sound: p.sound, ...courseOf(p) }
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
        if (a.paused !== b.paused || a.loop !== b.loop || !sameCourse(a, b)) return false
        return Math.abs(this.off(a, b, now)) < (a.paused ? JUMP_PAUSED : SAME_PLACE * Math.max(1, a.speed))
    }

    /** how far a is ahead of b; around the end of a loop the shorter way counts */
    private off(a: Place, b: Place, now: number) {
        const off = this.timeOf(a, now) - this.timeOf(b, now)
        const { length } = round(a.duration ? a : b)
        return a.loop && b.loop && length > 0 ? off - Math.round(off / length) * length : off
    }

    private timeOf(p: Place, now: number) {
        const time = p.time + (p.paused ? 0 : (Math.max(0, now - p.at) / 1000) * p.speed)
        const { start, end, length } = round(p)
        return p.loop && length > 0 && time >= end ? start + ((time - end) % length) : time
    }

    private read(path: string, output: string, now: number, course: EngineCourse): Place | null {
        const s = this.states[`${path}_${output}`]
        if (!s || s.isFadingOut || s.type === "item") return null
        return { time: Number(s.currentTime) || 0, at: s.at || now, duration: s.duration || 0, paused: !!s.paused, loop: !!s.loop, sound: !s.muted, ...courseOf(course) }
    }

    private clean() {
        for (const id of [...this.places.keys()]) if (!this.shown.some((s) => s.video === id)) this.places.delete(id)
    }
}
