// An output that got its pictures from the native engine needs its own page again, which first has to load and fade in.
// Until that page is complete its receivers and its window keep what they have. No Electron in here, so it can be tested on its own.

const LOOK_EVERY_MS = 50
const AT_MOST_MS = 5000

type Held = { timer: NodeJS.Timeout; waiting: (() => void)[] }

export class Handover {
    private held = new Map<string, Held>()

    constructor(private released: (id: string) => void) {}

    hold(id: string, ready: () => boolean) {
        const waiting = this.held.get(id)?.waiting || []
        this.end(id)
        const until = Date.now() + AT_MOST_MS
        const timer = setInterval(() => {
            if (!ready() && Date.now() < until) return
            this.end(id)
            this.released(id)
            for (const act of waiting) act()
        }, LOOK_EVERY_MS)
        this.held.set(id, { timer, waiting })
    }

    has(id: string) {
        return this.held.has(id)
    }

    /** its page is not needed any more */
    end(id: string) {
        clearInterval(this.held.get(id)?.timer)
        this.held.delete(id)
    }

    /** at once when the output is not held */
    when(id: string, act: () => void) {
        const held = this.held.get(id)
        if (held) held.waiting.push(act)
        else act()
    }
}
