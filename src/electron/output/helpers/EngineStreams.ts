// Which outputs can get their pictures from the native output engine. No Electron in here, so it can be tested on its own.

type Size = { width: number; height: number }
export type Served = { id: string; captures?: { [key: string]: boolean }; ndi: boolean; invisible: boolean; transparent: boolean; size?: Size; fps: number }
/** output: whose picture it is */
export type EngineStream = { id: string; output: string; width: number; height: number; fps: number }

/** the engine hands its finished pictures to NDI only, and they have no transparency */
export function engineCanServe(o: Served) {
    return !o.transparent && Object.entries(o.captures || {}).every(([key, on]) => key === "ndi" || !on)
}

const wantsPictures = (o: Served) => o.ndi && !!o.captures?.ndi && !!o.size?.width && !!o.size.height

/** a separate NDI output with the same content as the engine's screen needs no page and no video of its own */
export function follows(o: Served, screen: Size) {
    // enlarged pictures would be worse than those of an own page
    return o.invisible && wantsPictures(o) && engineCanServe(o) && o.size!.width <= screen.width && o.size!.height <= screen.height
}

const MAX_WITHOUT_SCREEN = 4 // as many as the engine takes

/** the hidden NDI outputs the engine draws a picture of their own for, because no engine output looks the same
 *  sameLook: null while that is not known; now: those that have one at present */
export function ownPictures(outputs: Served[], screens: { id: string; size: Size }[], sameLook: (a: string, b: string) => boolean | null, now: string[]): string[] {
    if (!screens.length) return []
    const area = (o: Served) => o.size!.width * o.size!.height
    const able = outputs.filter((o) => o.invisible && wantsPictures(o) && engineCanServe(o))
    // the largest one draws for the smaller ones
    able.sort((a, b) => area(b) - area(a) || +now.includes(b.id) - +now.includes(a.id))
    const own: { id: string; size: Size }[] = []
    for (const o of able) {
        const same = [...screens, ...own].map((other) => ({ other, same: sameLook(o.id, other.id) }))
        const unknown = same.some((s) => s.same === null)
        if (unknown ? !now.includes(o.id) : same.some((s) => s.same && follows(o, s.other.size))) continue
        if (own.length < MAX_WITHOUT_SCREEN) own.push({ id: o.id, size: o.size! })
    }
    return own.map((o) => o.id)
}

export function engineStreams(output: string, members: Served[]): EngineStream[] {
    return members.filter(wantsPictures).map((o) => ({ id: o.id, output, width: o.size!.width, height: o.size!.height, fps: o.fps }))
}
