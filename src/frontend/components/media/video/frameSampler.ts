/** Reads a small copy of a <video> without waiting for the GPU: draw small, start the read, collect it when it is done. */
export class FrameSampler {
    private canvas = new OffscreenCanvas(2, 2)
    private ctx = this.canvas.getContext("2d")
    private gl = new OffscreenCanvas(1, 1).getContext("webgl2")
    private texture: WebGLTexture | null = null
    private framebuffer: WebGLFramebuffer | null = null
    private buffer: WebGLBuffer | null = null
    private bytes = 0
    private destroyed = false

    constructor() {
        const gl = this.gl
        if (!gl) return
        this.texture = gl.createTexture()
        this.framebuffer = gl.createFramebuffer()
        this.buffer = gl.createBuffer()
        gl.bindTexture(gl.TEXTURE_2D, this.texture)
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR)
        gl.bindFramebuffer(gl.FRAMEBUFFER, this.framebuffer)
        gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, this.texture, 0)
    }

    /** RGBA pixels, top row first; null when the picture cannot be read */
    async capture(video: HTMLVideoElement, width: number, height: number): Promise<ArrayBuffer | null> {
        const { gl, ctx } = this
        if (!gl || !ctx || this.destroyed || gl.isContextLost()) return null
        try {
            if (this.canvas.width !== width || this.canvas.height !== height) {
                this.canvas.width = width
                this.canvas.height = height
            } else ctx.clearRect(0, 0, width, height)
            ctx.drawImage(video, 0, 0, width, height)

            gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, this.canvas)
            const bytes = width * height * 4
            gl.bindBuffer(gl.PIXEL_PACK_BUFFER, this.buffer)
            if (bytes !== this.bytes) {
                gl.bufferData(gl.PIXEL_PACK_BUFFER, bytes, gl.STREAM_READ)
                this.bytes = bytes
            }
            gl.readPixels(0, 0, width, height, gl.RGBA, gl.UNSIGNED_BYTE, 0)
            const sync = gl.fenceSync(gl.SYNC_GPU_COMMANDS_COMPLETE, 0)
            gl.flush()
            if (!sync) return null

            const done = await this.wait(gl, sync)
            gl.deleteSync(sync)
            if (!done || this.destroyed) return null

            const pixels = new Uint8Array(bytes)
            gl.getBufferSubData(gl.PIXEL_PACK_BUFFER, 0, pixels)
            return pixels.buffer
        } catch (err) {
            console.warn("[SharedFrames] cannot read the video:", err)
            return null
        }
    }

    private async wait(gl: WebGL2RenderingContext, sync: WebGLSync): Promise<boolean> {
        // far above a normal read (about 16 ms), so a stuck GPU ends in the fallback
        const limit = performance.now() + 1000
        while (!this.destroyed && !gl.isContextLost() && performance.now() < limit) {
            const status = gl.clientWaitSync(sync, 0, 0)
            if (status === gl.ALREADY_SIGNALED || status === gl.CONDITION_SATISFIED) return true
            if (status === gl.WAIT_FAILED) return false
            await new Promise((resolve) => setTimeout(resolve, 4))
        }
        return false
    }

    destroy() {
        this.destroyed = true
        this.gl?.getExtension("WEBGL_lose_context")?.loseContext()
    }
}
