.pragma library

// V+ reserves 35% for variation. Keep the display aspect ratio, and use the
// desktop client's codec-specific rate estimates and decoder limits.
function recommend(mbps, screen, refresh, limit, estimate) {
    const safe = Math.floor(Math.min(150000, mbps * 650) / 500) * 500
    if (!(safe >= 500) || !screen || screen.width <= 0 || screen.height <= 0)
        return null
    const high = refresh >= 115 ? 120 : refresh >= 85 ? 90 : refresh >= 58 ? 60 :
                 refresh >= 45 ? 50 : Math.max(30, refresh || 60)
    const standard = Math.min(60, high)
    let choice = null
    for (const scale of [1, 0.75, 0.5]) {
        const w = Math.round(screen.width * scale) & ~1
        const h = Math.round(screen.height * scale) & ~1
        if (!w || !h || (limit.width > 0 && limit.height > 0 && w * h > limit.width * limit.height))
            continue
        const rates = scale === 0.5 ? [high, standard, 30] : [high, standard]
        for (const fps of rates) {
            const ideal = estimate(w, h, fps)
            choice = {width: w, height: h, fps: fps, kbps: Math.min(safe, Math.ceil(ideal * 2 / 1000) * 1000)}
            if (ideal <= safe) return choice
        }
    }
    return choice
}
