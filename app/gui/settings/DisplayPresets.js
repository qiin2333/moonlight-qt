.pragma library

// Validate new fixed presets only. Never clamp the active or native mode.
const minWidth = 320
const maxWidth = 7680
const minHeight = 240
const maxHeight = 4320
const minFps = 10
const maxFps = 1000

function inRange(value, minimum, maximum) {
    return /^[1-9][0-9]{0,3}$/.test(value) && Number(value) >= minimum && Number(value) <= maximum
}

function valid(value, resolution) {
    if (!resolution)
        return inRange(value, minFps, maxFps)
    const parts = value.split("x")
    return parts.length === 2 && inRange(parts[0], minWidth, maxWidth)
           && inRange(parts[1], minHeight, maxHeight) && parts[0] % 2 === 0 && parts[1] % 2 === 0
}

function aboveRefreshRate(fps, refreshRate) {
    return refreshRate > 0 && Number(fps) > refreshRate + 3
}

function compare(a, b) {
    const left = a.split("x")
    const right = b.split("x")
    return Number(left[0]) - Number(right[0]) || Number(left[1] || 0) - Number(right[1] || 0)
}

// Older desktop builds accepted larger and odd dimensions and up to 9999 FPS.
// Keep those entries in the editor for removal, but don't offer them as new choices.
function legacyValue(value, resolution) {
    if (!resolution)
        return inRange(value, 10, 9999)
    const parts = value.split("x")
    return parts.length === 2 && inRange(parts[0], 256, 8192) && inRange(parts[1], 256, 8192)
}

function normalized(values, resolution, keepLegacy = false) {
    const result = []
    for (const value of values) {
        if ((valid(value, resolution) || (keepLegacy && legacyValue(value, resolution)))
                && result.indexOf(value) < 0)
            result.push(value)
    }
    return result.sort(compare)
}

// The active value may come from an older profile or have been removed from
// the menu. Show it without putting it back into the persistent list.
function choices(values, current) {
    return !current || values.indexOf(current) >= 0 ? values.slice() : values.concat(current).sort(compare)
}

function aspect(value) {
    const parts = value.split("x")
    let a = Number(parts[0])
    let b = Number(parts[1])
    while (b > 0) {
        const remainder = a % b
        a = b
        b = remainder
    }
    const w = parts[0] / a
    const h = parts[1] / a
    if (w === 8 && h === 5) return "16:10"
    if (w === 5 && h === 8) return "10:16"
    if (w === 7 && h === 3) return "21:9"
    if (w === 3 && h === 7) return "9:21"
    if (w > 40 || h > 40) return Math.round(w * 90 / h) / 10 + ":9"
    return w + ":" + h
}
