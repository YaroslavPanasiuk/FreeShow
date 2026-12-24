// The preview and the stage display show small pictures of the output window's own <video>, so the file is decoded once.
// Receiving side: sharedFramesClient.ts. Output side: sharedFramesSource.ts. The main process only connects the two windows.

/** preview or stage display -> output window */
export type SharedFrameRequest = { type: "want"; path: string; width: number } | { type: "stop"; path: string } | { type: "ack"; path: string }

// RGBA, or NV12 from the native engine: brightness, then colour at half the size, coded as in JPEG files
export type SharedFrame = { width: number; height: number; data: ArrayBuffer; nv12?: boolean }
/** output window -> preview or stage display; "alive" keeps a still picture (paused video) from counting as lost */
export type SharedFrameReply = ({ type: "frame"; path: string } & SharedFrame) | { type: "alive"; path: string }

/** the parts of a MessagePort used here */
export type FramePort = { postMessage: (message: any) => void; close: () => void; start?: () => void; onmessage: ((e: MessageEvent) => void) | null }

// the largest picture; a larger stage display scales it up
export const MAX_SHARED_WIDTH = 1280
// a wider preview plays the file itself
export const MAX_PREVIEW_WIDTH = 960
// small layout changes ask for nothing new
const WIDTH_STEP = 16
export const MAX_IN_FLIGHT = 2
// every second frame of 50/60 fps, every frame of 24/25/30 fps, with room for jitter
export const MIN_FRAME_INTERVAL_MS = 30
export const ALIVE_INTERVAL_MS = 500
// a playing video without a new frame for this long is no longer drawn (hidden window)
export const STALLED_AFTER_MS = 1000
export const SILENT_AFTER_MS = 2000
export const PENDING_LIMIT_MS = 500
export const RECONNECT_AFTER_MS = 3000

/** picture width to ask for, given the width on screen in pixels; 0: play the file itself */
export function sharedPictureWidth(width: number, isStage: boolean) {
    const stepped = Math.ceil(width / WIDTH_STEP) * WIDTH_STEP
    if (!isStage && stepped > MAX_PREVIEW_WIDTH) return 0
    return Math.min(stepped, MAX_SHARED_WIDTH)
}

/** size of the shared picture: the asked width, never above the video's own, with its aspect ratio */
export function sharedFrameSize(videoWidth: number, videoHeight: number, width: number) {
    if (!videoWidth || !videoHeight || !width) return null
    const w = Math.max(2, Math.round(Math.min(width, videoWidth, MAX_SHARED_WIDTH)))
    return { width: w, height: Math.max(2, Math.round((w * videoHeight) / videoWidth)) }
}
