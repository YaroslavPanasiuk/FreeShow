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

export function engineStreams(output: string, members: Served[]): EngineStream[] {
    return members.filter(wantsPictures).map((o) => ({ id: o.id, output, width: o.size!.width, height: o.size!.height, fps: o.fps }))
}
