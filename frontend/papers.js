// Printed sheets, curved surfaces and spring physics --------------------------

// Original decorative copy, typeset once and shared across the moving sheets.
// This layer is entirely local and never paints text from a user's documents.
const passages = [
  "The printed record brings together notices and public documents in the order in which they were received. The date of publication appears at the head of each issue.",
  "An index to the volume follows the last entry. Readers may consult the table of contents for a list of the agencies represented in these pages.",
  "From the earliest entries, the register has served as a daily record. Its pages are arranged for reference, with a short account at the beginning of each section.",
  "The original papers are preserved in the collection. Copies are made available for inspection in the reading room and for publication in the bound edition.",
  "The following pages contain a selection of notices. Each entry is listed by subject and includes a reference to the full text of the document.",
];
const printTitles = ["The Public Record", "Federal Register", "Notices", "The Archive"];

function printPage(edition) {
  const page = document.createElement("canvas");
  const w = page.width = 360, h = page.height = 510;
  const pen = page.getContext("2d");
  let seed = 298 + edition;
  const random = () => ((seed = Math.imul(1664525, seed) + 1013904223 >>> 0) / 4294967296);

  // Irregular pulp and fibres in the paper stock.
  const color = [[255, 250, 236], [245, 229, 195], [255, 254, 248], [246, 235, 214]][edition];
  const tile = document.createElement("canvas");
  tile.width = 72;
  tile.height = 102;
  const texture = tile.getContext("2d");
  const pixels = texture.createImageData(tile.width, tile.height);
  for (let i = 0; i < pixels.data.length; i += 4) {
    const tint = (random() + random() - 1.15) * 29;
    pixels.data[i] = color[0] + tint;
    pixels.data[i + 1] = color[1] + tint;
    pixels.data[i + 2] = color[2] + tint;
    pixels.data[i + 3] = 255;
  }
  texture.putImageData(pixels, 0, 0);
  pen.fillStyle = pen.createPattern(tile, "repeat");
  pen.fillRect(0, 0, w, h);
  pen.strokeStyle = "#88643320";
  pen.beginPath();
  for (let i = 0; i < 420; i++) {
    const x = random() * w, y = random() * h;
    pen.moveTo(x, y);
    pen.lineTo(x + random() * 4 - 2, y + random() * 5 - 2);
  }
  pen.stroke();

  const ink = "#493824";
  pen.fillStyle = ink;
  pen.textAlign = "center";
  pen.font = "small-caps 13px Georgia, serif";
  pen.fillText("F E D E R A L   R E G I S T E R", w / 2, 34);
  pen.fillRect(32, 44, w - 64, 1.4);
  pen.fillText(String(edition * 17 + 9), w / 2, 487);
  const titled = edition !== 1;
  if (titled) {
    pen.font = "bold 23px Georgia, serif";
    pen.fillText(printTitles[edition], w / 2, 85);
  }
  pen.textAlign = "left";
  pen.fillStyle = "#473625dd";
  const columns = edition === 2 ? 2 : 1;
  const width = columns === 1 ? 286 : 134;
  const step = columns === 1 ? 15 : 12;
  pen.font = columns === 1 ? "13px Georgia, serif" : "10px Georgia, serif";
  for (let col = 0; col < columns; col++) {
    let y = titled ? 117 : 73;
    const x = 37 + col * 152;
    const end = edition % 2 ? 460 : 413;
    for (let p = 0; y < end; p++) {
      let indent = 16, line = "";
      for (const word of passages[(edition + p + col) % passages.length].split(" ")) {
        if (pen.measureText(line + word).width > width - indent) {
          pen.fillText(line.trimEnd(), x + indent, y, width - indent);
          indent = 0;
          line = "";
          y += step;
        }
        if (y > end) break;
        line += word + " ";
      }
      if (y <= end) pen.fillText(line, x + indent, y, width);
      y += step * 1.55;
    }
  }
  // A few pen strokes in the lower margin and a faint proofreader's mark.
  if (edition % 2 === 0) {
    pen.lineWidth = 2.5;
    pen.strokeStyle = "#27394acd";
    pen.stroke(new Path2D("M196 456Q218 420 222 428T205 454Q238 432 230 449C217 468 244 432 241 446S276 418 270 431S249 461 267 447Q287 428 277 446T305 438M193 463Q250 448 313 451"));
    pen.lineWidth = 1.6;
    pen.strokeStyle = "#8740259c";
    pen.stroke(new Path2D("M30 171q-7 24-1 54m3 2-6 5M43 166q57 3 106 0"));
  }
  const curl = pen.createLinearGradient(0, 0, w, 0);
  curl.addColorStop(0, "#5a392735");
  curl.addColorStop(.06, "#5438200a");
  curl.addColorStop(.32, "#67492d00");
  curl.addColorStop(.9, "#714e2d0c");
  curl.addColorStop(1, "#5a392726");
  pen.fillStyle = curl;
  pen.fillRect(0, 0, w, h);
  return page;
}

// Coordinates are measured in page widths. Integrating the tangent along the
// spine keeps the paper's length constant as the two loose ends turn in the air.
const ROWS = 24;
const STEP = (510 / 360) / ROWS;
const { sin, cos } = Math;
const row = () => ({ x: 0, y: 0, z: 0, left: 0, right: 0, top: 0, bottom: 0, light: 0 });

function sheetRenderer(canvas, print) {
  const ctx = canvas.getContext("2d");
  const rows = Array.from({ length: ROWS + 1 }, row);
  return (pitch, yaw, bend, wave, twist) => {
    const unit = canvas.width / 2.2;
    const center = canvas.width / 2;
    let y = 0, z = 0;
    for (let i = 0; i <= ROWS; i++) {
      const v = i / ROWS - .5;
      // Keep each strip facing the camera even during a strong gust.
      const flex = bend * sin(v * 4.8 + wave) + .13 * sin(v * 8.9 - wave * 1.12);
      const angle = Math.max(-1.38, Math.min(1.38, pitch + flex));
      const cross = Math.max(-1.22, Math.min(1.22, yaw + twist * v));
      const r = rows[i];
      r.y = y;
      r.z = z;
      y += STEP * cos(angle);
      z += STEP * sin(angle);
      // Diffuse and grazing light from above and to the left.
      r.light = Math.min(1, .58 + .36 * cos(angle - .5) * cos(cross - .38) + .1 * sin(angle * 2));
      r.x = cross;
    }
    const mid = rows[ROWS / 2];
    const edge = new Path2D();
    for (let i = 0; i <= ROWS; i++) {
      const r = rows[i];
      const depth = sin(r.x) * .5;
      const curl = -(r.z - mid.z) * sin(yaw);
      const tilt = (r.x - yaw) * .29;
      const k = 1 - (r.z - mid.z) * .16;
      const half = cos(r.x) * .5;
      const dy = r.y - mid.y;
      // Opposing edges have independent apparent lengths under perspective.
      r.left = (curl - half) / (k + .16 * depth);
      r.right = (curl + half) / (k - .16 * depth);
      r.top = (dy + tilt) / (k + .16 * depth);
      r.bottom = (dy - tilt) / (k - .16 * depth);
      edge.lineTo(r.left, r.top);
    }
    // Slightly raised free corners, with a flatter edge near the binding.
    const first = rows[0], last = rows[ROWS];
    const bow = .074 * sin(yaw * 2 + wave);
    edge.quadraticCurveTo(
      (last.left + last.right) / 2, (last.top + last.bottom) / 2 - bow, last.right, last.bottom,
    );
    for (let i = ROWS - 1; i >= 0; i--) edge.lineTo(rows[i].right, rows[i].bottom);
    edge.quadraticCurveTo(
      (first.left + first.right) / 2, (first.top + first.bottom) / 2 + bow, first.left, first.top,
    );
    edge.closePath();

    ctx.resetTransform();
    ctx.clearRect(0, 0, canvas.width, canvas.height);
    ctx.setTransform(unit, 0, 0, unit, center, center);
    ctx.save();
    // A recessed, warm edge underneath the brighter cut face.
    ctx.translate(.003, .009);
    ctx.fillStyle = "#9e825e";
    ctx.fill(edge);
    ctx.restore();
    ctx.save();
    ctx.fillStyle = "#efe3cc";
    ctx.fill(edge);
    ctx.clip(edge);
    const strip = print.height / ROWS;
    for (let i = 0; i < ROWS; i++) {
      const a = rows[i], b = rows[i + 1];
      const dx = ((b.left - a.left) + (b.right - a.right)) / 2;
      const dy = ((b.top - a.top) + (b.bottom - a.bottom)) / 2;
      // Map narrow strips of the printed page into the projected surface. The
      // extra bleed at each join avoids hairlines at fractional pixel ratios.
      ctx.setTransform(
        (a.right - a.left + b.right - b.left) * unit / 2,
        (a.bottom - a.top + b.bottom - b.top) * unit / 2,
        dx * unit, dy * unit,
        center + (a.left + b.left - dx) * unit / 2,
        center + (a.top + b.top - dy) * unit / 2,
      );
      ctx.drawImage(print, 0, i * strip, print.width, strip, -.01, -.09, 1.02, 1.20);
    }
    ctx.setTransform(unit, 0, 0, unit, center, center);
    const slope = (first.bottom - first.top) / (first.right - first.left);
    const start = (first.top + first.bottom) / 2;
    const length = ((last.top + last.bottom) / 2 - start) / (1 + slope * slope);
    const light = ctx.createLinearGradient(0, start, -length * slope, start + length);
    for (let i = 0; i <= ROWS; i += 2) {
      const t = Math.max(0, Math.min(1, ((rows[i].top + rows[i].bottom) / 2 - start) / (length * (1 + slope * slope))));
      light.addColorStop(t, 'rgba(50,34,21,' + (1 - rows[i].light) + ')');
    }
    ctx.fillStyle = light;
    ctx.fillRect(-1.1, -1.1, 2.2, 2.2);
    ctx.restore();
    ctx.lineWidth = .008;
    ctx.strokeStyle = "rgba(255,249,221,.72)";
    ctx.stroke(edge);
  };
}

// Relative to the centre of the original façade. The last two distant pages
// use the negative space above and below the desktop search area instead.
const layout = [
  //   x      y     width  roll  pitch  yaw   bend   depth   print
  [-.615, -.38,    .192,   -34,  -.33,  .60,   .79,   .81,     0],
  [ .47,  -.485,   .127,    36,   .54, -.56,  -.78,   .48,     1],
  [ .615,  .24,    .221,    32,   .40, -.58,   .87,   1,       2],
  [-.615,  .045,   .116,   -61,  -.60, -.60,   .8,   .42,     1],
  [-.66,   .49,    .201,    60,  -.52,  .52,  -.88,   .96,     3],
  [ .57,  -.135,   .095,   -27,  -.5,   .52,   .83,   .52,     3],
  [-.19,  -.555,   .069,    46,   .63,  .55,  -.6,   .22,     2],
  [ .213,  .587,   .085,   -38,  -.72,  .55,   .63,   .31,     0],
  [ .30,   .115,   .098,   -51,  -.82,  .26,   .72,   .26,     3],
  [ .051,  .88,    .108,    32,   .56,  .33,  -.83,   .34,     0],
];

// The four printed editions are immutable and shared on subsequent visits.
const prints = [];
const nextFrame = () => new Promise(resolve => requestAnimationFrame(resolve));
const limit = (value, max) => Math.max(-max, Math.min(max, value));

export async function startPaperScene(field, subject, isHome) {
  // Give the browser a chance to service input between the four printed textures.
  while (prints.length < 4) {
    await nextFrame();
    if (!isHome()) return null;
    prints.push(printPage(prints.length));
  }
  const host = field.parentElement;
  const building = subject.querySelector("svg");
  const reduced = window.matchMedia("(prefers-reduced-motion: reduce)");
  const mouse = window.matchMedia("(hover: hover) and (pointer: fine) and (min-width: 821px) and (min-height: 541px)");
  const cursor = { x: 0, y: 0, vx: 0, vy: 0, active: false };
  const sheets = layout.map(([x, y, width, roll, pitch, yaw, bend, depth, print], i) => {
    const canvas = document.createElement("canvas");
    const render = sheetRenderer(canvas, prints[print]);
    const style = canvas.style;
    style.opacity = String(.24 + Math.sqrt(depth) * .76);
    style.filter = (depth < .45 ? "blur(1px) " : "") + "drop-shadow(2px 7px 6px rgba(7,9,13,.26))";
    field.append(canvas);
    return {
      canvas, render, x, y, width, roll, pitch, yaw, bend, depth,
      phase: 1.9 + i * 2.39996, rate: .52 + ((i * 17) % 11) * .035,
      baseX: 0, baseY: 0, size: 0, lastPaint: -1,
      dx: 0, dy: 0, vx: 0, vy: 0, gust: 0,
    };
  });
  let count = 0, mobile = false, paused = false, visible = true;
  let time = 0, last = 0, frame = 0;
  let left = 0, top = 0, width = 0, height = 0;
  let viewX = 0, viewY = 0;
  const leave = () => {
    cursor.active = false;
    cursor.vx = cursor.vy = 0;
  };
  const move = (event) => {
    if (event.pointerType !== "mouse") return;
    const x = event.clientX - left, y = event.clientY - top;
    cursor.vx += cursor.active ? limit(x - cursor.x, 32) : 0;
    cursor.vy += cursor.active ? limit(y - cursor.y, 32) : 0;
    cursor.x = x;
    cursor.y = y;
    cursor.active = true;
  };

  function draw(dt) {
    // A few pixels of depth-dependent parallax, separate from local forces.
    const follow = 1 - Math.exp(-3.5 * dt);
    viewX += ((cursor.active ? .5 - cursor.x / width : 0) - viewX) * follow;
    viewY += ((cursor.active ? .5 - cursor.y / height : 0) - viewY) * follow;
    const speed = cursor.active ? Math.min(1, Math.hypot(cursor.vx, cursor.vy) / 24) : 0;
    const decay = Math.exp(-3.2 * dt);
    for (let i = 0; i < count; i++) {
      const p = sheets[i];
      const t = time * p.rate, a = p.phase;
      const travel = p.size * (mobile ? .095 : .16);
      const breezeX = travel * (sin(t + a) + .41 * cos(t * .57 - a));
      const breezeY = travel * (.9 * cos(t * 1.37 + a) + .35 * sin(t * .49 + a));
      const parallax = 10 * p.depth ** 2;
      const homeX = p.baseX + breezeX + parallax * viewX;
      const homeY = p.baseY + breezeY + parallax * viewY;
      // A damped spring follows the page's moving rest position. A passing
      // pointer also imparts a short tangential impulse, even as it departs.
      if (cursor.active || p.dx || p.dy) {
        const x = homeX + p.dx - cursor.x, y = homeY + p.dy - cursor.y;
        const distance = Math.hypot(x, y);
        const reach = 96 + p.size * 1.12;
        const falloff = cursor.active ? Math.max(0, 1 - distance / reach) ** 2 : 0;
        const force = falloff * (14 + 85 * p.depth);
        const nx = distance > 1 ? x / distance : cos(a);
        const ny = distance > 1 ? y / distance : sin(a);
        const targetX = force * (nx + limit(cursor.vx / 50, .52));
        const targetY = force * (ny + limit(cursor.vy / 50, .52));
        p.vx += (46 * (targetX - p.dx) - 10.5 * p.vx) * dt;
        p.vy += (46 * (targetY - p.dy) - 10.5 * p.vy) * dt;
        p.dx += p.vx * dt;
        p.dy += p.vy * dt;
        p.gust = Math.max(p.gust * decay, falloff * speed * p.depth);
        if (!falloff && Math.abs(p.dx) + Math.abs(p.dy) + Math.abs(p.vx) + Math.abs(p.vy) < .01) {
          p.dx = p.dy = p.vx = p.vy = p.gust = 0;
        }
      }
      const offset = Math.hypot(p.dx, p.dy);
      const z = 1 + .052 * sin(t * .87 - a) * p.depth - offset * .0015;
      const roll = p.roll + 7 * sin(t * .81 + a) + 3.5 * cos(t * 1.1 - a) + .26 * p.dx - .1 * p.dy;
      const edge = p.size * 1.1;
      p.canvas.style.transform = `translate3d(${homeX + p.dx - edge}px,${homeY + p.dy - edge}px,0) rotate(${roll}deg) scale(${z})`;

      // The compositor moves the canvases every frame. Only the small printed
      // surfaces change at a lower rate when the sheets are distant or idle.
      const fps = mobile ? 15 : offset > 1 ? 45 : 12 + p.depth * 12;
      if (time - p.lastPaint < 1 / fps) continue;
      p.lastPaint = time;
      const flutter = p.gust * sin(time * 14 + a);
      p.render(
        p.pitch + .16 * sin(1.23 * t - a) + .005 * p.dy + .2 * flutter,
        p.yaw + .18 * cos(.91 * t + a) - .005 * p.dx,
        p.bend + .14 * sin(2.4 * t + a) + .23 * flutter,
        .43 * sin(t * 1.58 + a) + .26 * cos(t * 2.21 - a) + .35 * flutter,
        .28 * sin(t * 1.3 + a) + .22 * flutter,
      );
    }
    if (cursor.active) {
      const drag = Math.exp(-13 * dt);
      cursor.vx *= drag;
      cursor.vy *= drag;
    }
  }
  function tick(now) {
    frame = requestAnimationFrame(tick);
    if (last && now - last < (mobile ? 31 : 15)) return;
    const dt = last ? Math.min((now - last) / 1000, .04) : 0;
    last = now;
    time += dt;
    draw(dt);
  }
  function sync() {
    cancelAnimationFrame(frame);
    last = 0;
    leave();
    host.removeEventListener("pointermove", move);
    if (paused || document.hidden || !visible || reduced.matches) return;
    if (mouse.matches) host.addEventListener("pointermove", move, { passive: true });
    frame = requestAnimationFrame(tick);
  }
  function measure() {
    const box = field.getBoundingClientRect(), art = building.getBoundingClientRect();
    width = box.width || 1;
    height = box.height || 1;
    left = box.left;
    top = box.top;
    mobile = box.width <= 820 || window.innerHeight <= 540;
    count = box.width <= 540 ? 5 : mobile ? 6 : box.width <= 1100 ? 7 : box.height < box.width * .4 ? 8 : 10;
    const cx = art.left - box.left + art.width / 2, cy = art.top - box.top + art.height / 2;
    const ratio = Math.min(window.devicePixelRatio || 1, 2);
    sheets.forEach((p, i) => {
      const style = p.canvas.style;
      style.display = i < count ? "block" : "none";
      if (i >= count) return;
      const nearBuilding = i < 8;
      p.size = art.width * p.width;
      const x = nearBuilding ? cx + p.x * art.width : p.x * box.width;
      p.baseX = Math.min(box.width - p.size * .98, x);
      const y = mobile && i === 4 ? .42 : p.y;
      p.baseY = nearBuilding ? cy + y * art.height : y * box.height;
      style.width = style.height = p.size * 2.2 + "px";
      p.canvas.width = p.canvas.height = Math.ceil(p.size * 2.2 * ratio);
      p.lastPaint = -1;
    });
    leave();
    draw(0);
  }
  const resize = new ResizeObserver(measure);
  resize.observe(field);
  resize.observe(building);
  const visibility = new IntersectionObserver(([entry]) => {
    visible = entry.isIntersecting;
    sync();
  });
  visibility.observe(field);
  host.addEventListener("pointerleave", leave);
  window.addEventListener("blur", leave);
  document.addEventListener("visibilitychange", sync);
  reduced.addEventListener("change", sync);
  mouse.addEventListener("change", sync);

  return {
    pause(value) { paused = value; sync(); },
    destroy() {
      cancelAnimationFrame(frame);
      resize.disconnect();
      visibility.disconnect();
      host.removeEventListener("pointermove", move);
      host.removeEventListener("pointerleave", leave);
      window.removeEventListener("blur", leave);
      document.removeEventListener("visibilitychange", sync);
      reduced.removeEventListener("change", sync);
      mouse.removeEventListener("change", sync);
      field.replaceChildren();
    },
  };
}
