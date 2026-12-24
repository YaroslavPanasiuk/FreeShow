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
        RenderGroups.setLeader(null)
        RenderGroups.onMembership = null
        all.forEach((id) => RenderGroups.remove(id))
    })

    it("the first page renders for the others", () => {
        add("a", "b", "c")
        expect(shownBy()).toEqual({ a: "a", b: "a", c: "a" })
    })

    it("a leader renders for the others, whichever came first", () => {
        add("a", "b", "c")
        RenderGroups.setLeader("b")
        expect(shownBy()).toEqual({ a: "b", b: "b", c: "b" })
        RenderGroups.setLeader(null)
        expect(new Set(Object.values(shownBy())).size).toBe(1)
    })

    it("those a leader does not take share among themselves", () => {
        add("a", "b", "c", "d")
        const refused = new Set(["a", "d"])
        RenderGroups.setLeader("b", (id) => !refused.has(id))
        expect(shownBy()).toEqual({ a: "a", b: "b", c: "b", d: "a" })
        refused.delete("a")
        RenderGroups.recheck()
        expect(shownBy()).toEqual({ a: "b", b: "b", c: "b", d: "d" })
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
        RenderGroups.setLeader("a", () => false)
        expect(shownBy()).toEqual({ a: "a", b: "b", c: "c", d: "c" })
    })

    it("an output joins the leader only when both show the same, and leaves with its own content", () => {
        add("a")
        RenderGroups.setLeader("a", () => true)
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
