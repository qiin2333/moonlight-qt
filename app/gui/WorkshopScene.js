.pragma library

// V+ WorkshopScene uses a 2x sprite sheet and a 500 x 300 logical canvas.
function ease(t, start, duration) {
    const u = Math.max(0, Math.min(1, (t - start) / duration))
    return u * u * (3 - 2 * u)
}

function draw(c, atlas, progress, time, outro) {
    const sin = Math.sin, cos = Math.cos
    const t = progress * 12
    const drive = ease(outro, .22, .76)
    function part(x, y, w, h, left, top) {
        c.drawImage(atlas, x*2, y*2, w*2, h*2, left, top, w, h)
    }
    function layer(x, y, degrees, scale) {
        c.save()
        c.translate(x, y)
        if (degrees) c.rotate(degrees * Math.PI / 180)
        if (scale) c.scale(scale, scale)
    }
    function pivot(x, y, degrees) {
        c.translate(x, y)
        c.rotate(degrees * Math.PI / 180)
        c.translate(-x, -y)
    }
    function line(x, y, x2, y2, color, width) {
        c.beginPath()
        c.lineCap = "round"
        c.strokeStyle = color
        c.lineWidth = width
        c.moveTo(x, y)
        c.lineTo(x2, y2)
        c.stroke()
    }
    function tire(x, y, angle, scale) {
        layer(x, y, angle, scale)
        part(360,702,60,60,-30,-30)
        c.restore()
    }
    part(0,0,500,300,0,0)
    const tint = c.createLinearGradient(0,0,0,215)
    tint.addColorStop(0, "rgba(57,197,187,0.28)")
    tint.addColorStop(1, "rgba(57,197,187,0)")
    c.fillStyle = tint
    c.fillRect(0,0,500,215)
    layer(138,88,-18)
    let px = -164, py = 0
    for (let a = Math.PI + .06; a < 5.75; a += .06) {
        const x = 164*cos(a), y = 42*sin(a)
        line(px,py,x,y,"rgba(255,241,186,0.45)",1.5)
        px = x
        py = y
    }
    const angle = 4.55 + progress*1.06
    const sx = 164*cos(angle), sy = 42*sin(angle)
    line(sx-9,sy,sx+9,sy,"#ffe9a9",3)
    line(sx,sy-9,sx,sy+9,"#ffe9a9",3)
    c.restore()

    const base = 1-ease(t,.25,1.65), cab = 1-ease(t,5.9,1.7), rack = 1-ease(t,8.65,1.5)
    const hook = t < 4 ? 136-225*base-208*ease(t,1.96,1.05) : 68-192*cab-177*ease(t,7.68,.85)
    if (hook > -30) {
        for (const x of [304,328]) line(x,0,x,hook-19,"#ffda92",3)
        for (const x of [263,374]) line(316,hook-11,x,hook+30,"#ffda92",3)
        c.fillStyle = "#36314d"
        c.fillRect(295,hook-28,42,18)
        for (let i=0;i<3;i++) line(300+i*12,hook-14,310+i*12,hook-24,"#ffcc64",5)
    }
    layer(57*drive,0)
    part(1,490,232,72,200,152-225*base)
    part(225,551,204,102,216,81-192*cab)
    part(38,656,134,84,259,36-137*rack)
    layer(267,97-137*rack,-11)
    c.scale(.12+.88*ease(t,10.13,1.05),1)
    part(214,696,112,46,-56,-23)
    c.restore()
    for (let i=0;i<3;i++) {
        const u = ease(t,2.32+i*.97,1.22), x = 246+71*i, offset = (539-x)*(1-u)
        tire(x+offset,216-9*sin(Math.PI*u),(offset+57*drive)*2.29,1)
    }
    c.restore()

    const wheel = ease(t,2.46,.88)-ease(t,5.82,.75)
    const high = ease(t,6.24,.95)-ease(t,11.47,.53)
    const travel = 22*wheel+9*high+61*drive
    const bob = sin(travel*.38)+.55*sin(travel*.83)
    let lag = 12
    for (const hit of [2.02,3.64,4.56,5.52,7.8,8.49,10.32,11.29])
        if (Math.abs(t-hit) < Math.abs(lag)) lag = t-hit
    const reach = ease(lag,-.27,.27)-ease(lag,.25,.17), win = ease(outro,0,.25)
    layer(travel,bob)
    layer(2,42,0,.72)
    part(222,301,165,151,31,77)
    const breath = 3*wheel-1.6*sin(time*3.8)
    layer(0,breath)
    pivot(113,203,4+5*wheel+3*reach-6*win)
    c.save()
    pivot(99,156,-72+32*wheel+8*sin(time*4)+win*(96+23*sin(time*13)))
    part(434,380,53,40,62,130)
    c.restore()
    part(387,306,68,74,85,141)
    layer(3+2*reach,0)
    pivot(110,148,10*wheel-5*high-5+3*sin(time*3.1)-5*win)
    part(4,306,218,175,4,1)
    if (time%2.75 > 2.6 || win>.5) part(4,744,76,24,74,112)
    else part(393,422,78,43,73+reach,97+1.5*wheel-high)
    if (win>.3 || reach>.7) part(486,427,26,26,101,125)
    else part(480,466,28,19,101,129)
    c.restore()
    c.restore()
    part(409,655,49,40,119,145)
    layer(159,171,9*sin(time*5))
    part(458,679,52,64,-19,-26)
    c.restore()
    part(428,730,22,20,145,158-2*sin(time*5))
    layer(49+3*sin(time*3),133+breath+4*sin(time*4),0,.55+.33*wheel)
    part(465,320,36,46,-18,-23)
    c.restore()
    c.restore()
    part(233,451,167,99,11,161)
    for (let j=0;j<3;j++) tire(49+47*j,232,travel*3.25,.72)
    const tipX = 193+8*wheel-10*win, tipY = 176+26*wheel-28*high+6*sin(time*3)-48*win
    const x = tipX+reach*(220+26*wheel+12*high-travel-tipX)
    const y = tipY+reach*(190+26*wheel-31*high-bob-tipY)
    const ex = 148+14*wheel+7*reach, ey = 144+15*wheel-28*high-20*win+4*sin(time*3)
    const a = Math.atan2(y-184,x-145)*.7, wx = x-34*cos(a), wy = y-34*sin(a)
    for (const outer of [true,false]) {
        const color = outer ? "#233839" : "#de683b", stroke = outer ? 21 : 15
        line(145,193,ex,ey,color,stroke)
        line(ex,ey,wx,wy,color,stroke)
    }
    part(467,500,34,34,128,176)
    part(467,500,34,34,ex-17,ey-17)
    layer(wx,wy,a*180/Math.PI)
    part(447,535,56,34,-16,-17)
    c.restore()
    if (reach>.92 && sin(time*21)>0) {
        for (let j=0;j<3;j++) {
            const d = -2.45+j*1.2
            line(x+6*cos(d),y+6*sin(d),x+20*cos(d),y+20*sin(d),"#ffec93",3)
        }
    }
    c.restore()
    if (outro>.12) {
        const u = ease(outro,.12,.26)
        layer(306,52,-9,.83*u+.18*sin(u*Math.PI))
        part(0,562,200,70,-98,-35)
        c.restore()
    }
}
