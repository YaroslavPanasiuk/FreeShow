// Shows one frame of a test clip in Chromium with the style text of FreeShow's Video.svelte, and saves the means of small blocks for look_test.
// Usage: electron tests/reference <clip> <seconds> <result file>
const { app, BrowserWindow } = require("electron")
const fs = require("fs")
const { pathToFileURL } = require("url")

const BLOCK = 20
const BEHIND = [40, 80, 120]
// name, width, height, FreeShow's settings, the same as the engine gets them
const CASES = [
    ["plain", 1920, 1080, {}, {}],
    ["hue", 1920, 1080, { filter: "hue-rotate(90deg)" }, { filter: [["hue-rotate", 90]] }],
    ["invert", 1920, 1080, { filter: "invert(0.7)" }, { filter: [["invert", 0.7]] }],
    ["grayscale", 1920, 1080, { filter: "grayscale(0.6)" }, { filter: [["grayscale", 0.6]] }],
    ["sepia", 1920, 1080, { filter: "sepia(0.8)" }, { filter: [["sepia", 0.8]] }],
    ["brightness", 1920, 1080, { filter: "brightness(1.6)" }, { filter: [["brightness", 1.6]] }],
    ["contrast", 1920, 1080, { filter: "contrast(1.8)" }, { filter: [["contrast", 1.8]] }],
    ["saturate", 1920, 1080, { filter: "saturate(2)" }, { filter: [["saturate", 2]] }],
    ["opacity", 1920, 1080, { filter: "opacity(0.4)" }, { filter: [["opacity", 0.4]] }],
    ["order", 1920, 1080, { filter: "brightness(2) contrast(0.5) hue-rotate(200deg) saturate(3)" }, { filter: [["brightness", 2], ["contrast", 0.5], ["hue-rotate", 200], ["saturate", 3]] }],
    ["blur 2", 1920, 1080, { filter: "blur(2px)" }, { filter: [["blur", 2]] }],
    ["blur 7", 1920, 1080, { filter: "blur(7px)" }, { filter: [["blur", 7]] }],
    ["blur 40", 1920, 1080, { filter: "blur(40px)" }, { filter: [["blur", 40]] }],
    ["blur 100", 1920, 1080, { filter: "blur(100px)" }, { filter: [["blur", 100]] }],
    ["blur between", 1920, 1080, { filter: "invert(1) blur(10px) contrast(2) opacity(0.7)" }, { filter: [["invert", 1], ["blur", 10], ["contrast", 2], ["opacity", 0.7]] }],
    ["blur with bars", 1440, 1080, { filter: "blur(12px)" }, { filter: [["blur", 12]] }],
    ["flipped", 1920, 1080, { flipped: true }, { flip: [true, false] }],
    ["both flipped, bars", 1440, 1080, { flipped: true, flippedY: true, filter: "saturate(0.5)" }, { flip: [true, true], filter: [["saturate", 0.5]] }],
    ["start", 1440, 1080, { fit: "cover", position: "0% 0%" }, { fit: "cover", at: 0 }],
    ["end, flipped", 1440, 1080, { fit: "cover", position: "100% 100%", flipped: true }, { fit: "cover", at: 1, flip: [true, false] }],
    ["blurred bars", 1440, 1080, { fit: "blur" }, { fit: "blur", behind: [6, 0.3] }],
    ["blurred bars, filter", 1440, 1080, { fit: "blur", blur: 20, opacity: 0.6, flipped: true, filter: "saturate(2) blur(8px)" }, { fit: "blur", behind: [20, 0.6], flip: [true, false], filter: [["saturate", 2], ["blur", 8]] }]
]

// as in Video.svelte
function page(clip, s) {
    const scale = `transform: scale(${s.flipped ? "-1" : "1"}, ${s.flippedY ? "-1" : "1"});`
    const style = `width: 100%;height: 100%;object-fit: ${s.fit === "blur" ? "contain" : s.fit || "contain"};object-position: ${s.fit === "cover" ? s.position || "center" : "center"};filter: ${s.filter || ""};${scale}mix-blend-mode: normal;`
    const behind = `position: absolute;filter: ${s.filter || ""} blur(${s.blur ?? 6}px) opacity(${s.opacity || 0.3});object-fit: cover;width: 100%;height: 100%;${scale}`
    const video = (css) => `<video muted preload="auto" src="${clip}" style="${css}"></video>`
    return `<body style="margin:0;overflow:hidden;background:rgb(${BEHIND})"><div style="display:flex;width:100vw;height:100vh;place-content:center">${s.fit === "blur" ? video(behind) : ""}${video(style)}</div></body>`
}

app.commandLine.appendSwitch("force-device-scale-factor", "1")
app.commandLine.appendSwitch("force-color-profile", "srgb")
app.whenReady().then(async () => {
    const [clip, seconds, out] = process.argv.slice(-3)
    const parts = []
    for (const [name, width, height, style, look] of CASES) {
        const win = new BrowserWindow({ width, height, show: false, frame: false, enableLargerThanScreen: true, webPreferences: { offscreen: true, webSecurity: false } })
        win.setContentSize(width, height)
        const file = `${out}.html`
        fs.writeFileSync(file, page(pathToFileURL(clip).href, style))
        await win.loadFile(file)
        await win.webContents.executeJavaScript(`Promise.all([...document.querySelectorAll("video")].map((v) => new Promise((done, fail) => {
            v.onerror = () => fail(new Error("cannot play"))
            v.requestVideoFrameCallback(function shown(_, f) { Math.abs(f.mediaTime - ${seconds}) < 0.011 ? done() : v.requestVideoFrameCallback(shown) })
            v.currentTime = ${seconds} + 0.001
        })))`)
        await new Promise((r) => setTimeout(r, 300))
        const image = await win.webContents.capturePage()
        const size = image.getSize()
        if (size.width !== width || size.height !== height) throw new Error(`${name}: ${size.width}x${size.height}`)
        const bgra = image.toBitmap()
        if (process.env.PICTURES) fs.writeFileSync(`${out}.${name}.png`, image.toPNG())
        const means = Buffer.alloc((width / BLOCK) * (height / BLOCK) * 3)
        for (let i = 0, y = 0; y < height; y += BLOCK)
            for (let x = 0; x < width; x += BLOCK, i += 3) {
                const sum = [0, 0, 0]
                for (let b = y; b < y + BLOCK; b++) for (let a = x; a < x + BLOCK; a++) for (let k = 0; k < 3; k++) sum[k] += bgra[(b * width + a) * 4 + 2 - k]
                for (let k = 0; k < 3; k++) means[i + k] = Math.round(sum[k] / BLOCK / BLOCK)
            }
        parts.push(Buffer.from(JSON.stringify({ name, width, height, look }) + "\n"), means)
        console.log(name)
        win.destroy()
        fs.unlinkSync(file)
    }
    fs.writeFileSync(out, Buffer.concat(parts))
    app.exit(0)
}).catch((e) => (console.error(e), app.exit(1)))
app.on("window-all-closed", () => {})
