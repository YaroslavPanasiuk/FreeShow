// A build with changes of its own is named after the official version it is made from: "1.6.9+engine.1".
// By the rules for version numbers, everything after the "+" is ignored when versions are compared.

export function officialVersion(version: string) {
    return version.split("+")[0]
}

export function isCustomBuild(version: string) {
    return version.includes("+")
}

export function isOtherVersion(currentVersion: string, latestVersion: string) {
    return !!latestVersion && officialVersion(currentVersion) !== latestVersion
}
