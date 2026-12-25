// Which outputs stay with FreeShow's own windows while the native engine runs, and until when. A video the engine cannot play keeps
// them only as long as it is there. No Electron in here, so it can be tested on its own.

const GONE_FOR_MS = 1000 // the picture may fade a little longer than the sound
const READ_AGAIN_AFTER_MS = 30_000 // the drive may be back
const AT_ONCE_MS = 10_000
const FORMAT = "video format not supported" // how the engine's message begins

type Refusal = { paths: Set<string>; goneSince: number | null; stays: boolean }

export class EngineRefusals {
    private outputs = new Map<string, Refusal>()
    private bad = new Map<string, number>() // by path; until when
    private returned = new Map<string, { at: number; paths: Set<string> }>()
    private states: any = {}

    has(output: string) {
        return this.outputs.has(output)
    }

    /** some of them can come back by themselves */
    get waiting() {
        return [...this.outputs.values()].some((r) => !r.stays)
    }

    /** the engine cannot show this output, whatever plays on it */
    output(output: string) {
        this.outputs.set(output, { paths: new Set(), goneSince: null, stays: true })
    }

    /** the engine cannot play this video, which is on this output */
    video(output: string, path: string, reason: string, now = Date.now()) {
        this.bad.set(path, Math.max(this.bad.get(path) || 0, reason.startsWith(FORMAT) ? Infinity : now + READ_AGAIN_AFTER_MS))
        const refusal = this.outputs.get(output) || { paths: new Set<string>(), goneSince: null, stays: false }
        refusal.paths.add(path)
        refusal.goneSince = null
        // it came back too early, because nobody tells when this video ends
        const last = this.returned.get(output)
        if (last?.paths.has(path) && now - last.at < AT_ONCE_MS && !this.plays(output, path)) refusal.stays = true
        this.outputs.set(output, refusal)
    }

    /** the first of these videos that the engine cannot play */
    known(paths: string[], now = Date.now()) {
        return paths.find((path) => (this.bad.get(path) || 0) > now)
    }

    /** the output was switched off */
    forget(output: string) {
        this.outputs.delete(output)
        this.returned.delete(output)
    }

    /** FreeShow's playing states */
    update(states: any) {
        this.states = states || {}
    }

    /** the outputs that can go back to the engine now, each once */
    free(now = Date.now()) {
        const free: string[] = []
        for (const [output, r] of [...this.outputs]) {
            if (r.stays) continue
            if ([...r.paths].some((path) => this.plays(output, path))) r.goneSince = null
            else r.goneSince ??= now
            if (r.goneSince === null || now - r.goneSince < GONE_FOR_MS) continue
            this.outputs.delete(output)
            this.returned.set(output, { at: now, paths: r.paths })
            free.push(output)
        }
        return free
    }

    private plays(output: string, path: string) {
        const state = this.states[`${path}_${output}`]
        return !!state && state.type !== "item"
    }
}
