// Fractal tree. Mouse X sets the branch angle, mouse Y the depth; it sways in the wind. Click to change season.
//   novac examples/kits/sdl_tree.nv
let S = Std.SDL;
let headless = Cli.flags["headless"] == true;
let maxFrames = Cli.options["frames"] != null ? Std.int(Cli.options["frames"]) : 0;
let shot = Cli.options["shot"];

let PI = 3.14159265358979;
let W = 760;
let H = 560;
let win = S.window("fractal tree", W, H, { headless: headless });
let spread = 0.5;
let depth = 9;
let t = 0;
let season = 0;
let leafCols = ["#5fd35f", "#ff9f40", "#ffd1e6", "#e8f4ff"];
let skyCols = ["#bfe6ff", "#f3d9b5", "#cfe0ff", "#2a3550"];
let frame = 0;

function branch(x, y, ang, len, d) {
    let x2 = x + Std.Math.cos(ang) * len;
    let y2 = y + Std.Math.sin(ang) * len;
    win.color(d > 3 ? "#5b3a21" : "#7a5230");
    for let o = 0; o < Std.Math.max(1, d - 3); o++ { win.line(x + o - 1, y, x2 + o - 1, y2); }
    if d <= 0 {
        win.color(leafCols[season]);
        win.fillCircle(x2, y2, 3);
        return null;
    }
    let sway = Std.Math.sin(t * 1.3 + d * 0.7) * 0.04 * (10 - d) * 0.3;
    branch(x2, y2, ang - spread + sway, len * 0.76, d - 1);
    branch(x2, y2, ang + spread + sway, len * 0.76, d - 1);
}

win.run((dt, events) => {
    for let e of events {
        if e.type == "key" && e.down && e.key == "Escape" { return false; }
        if e.type == "click" && e.down { season = (season + 1) % 4; }
        if e.type == "mouse" {
            spread = 0.15 + e.x / W * 0.9;
            depth = 5 + Std.Math.floor((1 - e.y / H) * 6);
        }
    }
    t += dt;
    win.clear(skyCols[season]);
    win.color(season == 3 ? "#e8f4ff" : "#4f9a3a");
    win.fillRect(0, H - 50, W, 50);
    branch(W / 2, H - 50, -PI / 2, 120, depth);
    win.color(season == 3 ? "white" : "#222");
    win.text(10, 10, "mouse: angle + depth   click: season");
    frame++;
    if maxFrames > 0 && frame >= maxFrames {
        if shot != null { win.screenshot(shot); }
        return false;
    }
}, { fps: 30 });
