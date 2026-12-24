import { OUTPUT } from "../../../../types/Channels"
import { send } from "../../../utils/request"
import { FrameSampler } from "./frameSampler"
import { SharedFramesClient } from "./sharedFramesClient"
import { SharedFramesSource } from "./sharedFramesSource"

// this window's ends of the links; the ports come from the main process through the preload
export const sharedFramesClient = new SharedFramesClient((outputId) => send(OUTPUT, ["SHARED_FRAMES_CONNECT"], { outputId }))
export const sharedFramesSource = new SharedFramesSource(() => new FrameSampler())

window.addEventListener("message", (e: MessageEvent) => {
    if (e.source !== window || e.data?.type !== "SHARED_FRAMES_PORT") return
    const { linkId, outputId, role } = e.data
    const port = e.ports[0] || null
    if (role === "source") sharedFramesSource.setPort(linkId, outputId, port)
    else sharedFramesClient.setPort(outputId, linkId || "", port)
})
