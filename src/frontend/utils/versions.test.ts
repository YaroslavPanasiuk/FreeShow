import { describe, expect, it } from "vitest"
import { isCustomBuild, isOtherVersion, officialVersion } from "./versions"

describe("versions", () => {
    it("knows a build with changes of its own", () => {
        expect(isCustomBuild("1.6.9+engine.1")).toBe(true)
        expect(isCustomBuild("1.6.9-beta.1")).toBe(false)
        expect(officialVersion("1.6.9-beta.1+engine.12")).toBe("1.6.9-beta.1")
        expect(officialVersion("1.6.9")).toBe("1.6.9")
    })

    it("tells about another official version only", () => {
        expect(isOtherVersion("1.6.9+engine.1", "1.6.9")).toBe(false)
        expect(isOtherVersion("1.6.9+engine.1", "1.6.10")).toBe(true)
        expect(isOtherVersion("1.6.9-beta.1+engine.1", "1.6.9")).toBe(true)
        // as before for the official ones
        expect(isOtherVersion("1.6.9", "1.6.9")).toBe(false)
        expect(isOtherVersion("1.6.9", "1.6.10")).toBe(true)
        expect(isOtherVersion("1.6.9", "")).toBe(false)
    })
})
