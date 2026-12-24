import { afterEach, beforeEach, describe, expect, it, vi } from "vitest"
import { RenderGroups } from "./RenderGroups"

const config: any = { bounds: { width: 1920, height: 1080 }, style: "a" }

/** outputs whose pages are still and show the same */
function add(...ids: string[]) {
    for (const id of ids) {
        RenderGroups.register(id, { ...config })
        RenderGroups.setRenderable(id, true)
    }
    sign(Object.fromEntries(all.concat(ids).map((id) => [id, "same"])))
    all.push(...ids)
    still(...ids)
}
const all: string[] = []
const signs: { [id: string]: string } = {}
const sign = (s: { [id: string]: string }) => RenderGroups.setSignatures(Object.assign(signs, s))
const still = (...ids: string[]) => ids.forEach((id) => RenderGroups.setPageState(id, false, "content", RenderGroups.stamp(id)))
const shownBy = () => Object.fromEntries(all.map((id) => [id, RenderGroups.rendererOf(id)]))

describe("RenderGroups", () => {
    beforeEach(() => {
        all.length = 0
        for (const id of Object.keys(signs)) delete signs[id]
    })
    afterEach(() => {
        RenderGroups.setLeaders([])
        RenderGroups.onMembership = null
        all.forEach((id) => RenderGroups.remove(id))
    })

    it("the first page renders for the others", () => {
        add("a", "b", "c")
        expect(shownBy()).toEqual({ a: "a", b: "a", c: "a" })
    })

    it("a leader renders for the others, whichever came first", () => {
        add("a", "b", "c")
        RenderGroups.setLeaders(["b"])
        expect(shownBy()).toEqual({ a: "b", b: "b", c: "b" })
        RenderGroups.setLeaders([])
        expect(new Set(Object.values(shownBy())).size).toBe(1)
    })

    it("those a leader does not take share among themselves", () => {
        add("a", "b", "c", "d")
        const refused = new Set(["a", "d"])
        RenderGroups.setLeaders(["b"], (_, id) => !refused.has(id))
        expect(shownBy()).toEqual({ a: "a", b: "b", c: "b", d: "a" })
        refused.delete("a")
        RenderGroups.recheck()
        expect(shownBy()).toEqual({ a: "b", b: "b", c: "b", d: "d" })
    })

    it("two leaders that look the same render for themselves, each with its own followers", () => {
        add("a", "b", "c", "d", "e")
        const small = new Set(["d"])
        RenderGroups.setLeaders(["a", "b"], (leader, id) => id !== "e" && (leader === "b" || !small.has(id)))
        expect(shownBy()).toEqual({ a: "a", b: "b", c: "a", d: "b", e: "e" })
        // one that could now have either stays where it is
        small.clear()
        RenderGroups.recheck()
        expect(shownBy()).toEqual({ a: "a", b: "b", c: "a", d: "b", e: "e" })
        RenderGroups.setLeaders(["b"], (_, id) => id !== "e")
        still("a", "c")
        expect(shownBy()).toMatchObject({ b: "b", c: "b", d: "b" })
        expect(shownBy().e).not.toBe("b")
    })

    it("tells whether two outputs are to look the same, also before their pages do", () => {
        add("a", "b")
        const looks = vi.fn()
        RenderGroups.onLooks = looks
        expect(RenderGroups.sameLook("a", "b")).toBe(true)
        RenderGroups.setPageState("b", true, "", RenderGroups.stamp("b"))
        expect(RenderGroups.sameLook("a", "b")).toBe(true)
        RenderGroups.updateConfig("b", { ...config, style: "other" })
        expect(RenderGroups.sameLook("a", "b")).toBe(false)
        expect(looks).toHaveBeenCalled()
        RenderGroups.register("c", { ...config })
        all.push("c")
        expect(RenderGroups.sameLook("a", "c")).toBe(null)
        RenderGroups.onLooks = null
    })

    it("other groups do not notice the leader", () => {
        add("a", "b")
        sign({ c: "other", d: "other" })
        RenderGroups.register("c", { ...config })
        RenderGroups.register("d", { ...config })
        all.push("c", "d")
        RenderGroups.setRenderable("c", true)
        RenderGroups.setRenderable("d", true)
        sign({ c: "third", d: "third" })
        still("c", "d")
        RenderGroups.setLeaders(["a"], () => false)
        expect(shownBy()).toEqual({ a: "a", b: "b", c: "c", d: "c" })
    })

    it("an output joins the leader only when both show the same, and leaves with its own content", () => {
        add("a")
        RenderGroups.setLeaders(["a"], () => true)
        add("b")
        expect(shownBy()).toEqual({ a: "a", b: "a" })
        const changes = vi.fn()
        RenderGroups.onMembership = changes
        sign({ b: "different" })
        expect(shownBy()).toEqual({ a: "a", b: "b" })
        sign({ b: "same" })
        expect(shownBy()).toEqual({ a: "a", b: "b" }) // its page has not said yet that it applied this
        still("b")
        expect(shownBy()).toEqual({ a: "a", b: "a" })
        expect(changes).toHaveBeenCalledTimes(2)
    })
})
