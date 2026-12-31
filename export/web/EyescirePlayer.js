/* Eyescire Player — Canvas2D game player for exported HTML games (JavaScript EyescirePlayer) */
(function (global) {
  'use strict';

  const UI_CANVAS_W = 1280;
  const UI_CANVAS_H = 720;

  const VK = {
    LEFT: 37, UP: 38, RIGHT: 39, DOWN: 40,
    A: 65, D: 68, S: 83, W: 87, ESCAPE: 27,
    TAB: 9, RETURN: 13, SPACE: 32, SHIFT: 16
  };

  let canvas, ctx;
  let viewW = UI_CANVAS_W, viewH = UI_CANVAS_H;
  let camX = 0, camY = 0, camZoom = 1;
  let uiCx = 0, uiCy = 0, uiScaleX = 1, uiScaleY = 1;
  let entities = [];
  let idToSlot = new Map();
  let selfSlot = -1;
  let keysDown = new Set();
  let mouseX = -1, mouseY = -1, mouseDown = false, mousePressed = false, mouseRightHit = false;
  const mouseRightPressed = () => mouseRightHit;
  let uiFocus = -1, uiDrag = -1, uiBlink = 0;
  let keysPressed = new Set();
  let uiAlphaMul = 1;
  let images = new Map();
  let scriptModules = {};
  let lastTime = 0;
  let dtSeconds = 1 / 60;
  let running = false;
  let projectName = 'Game';

  function rgb(r, g, b) { return `rgb(${r},${g},${b})`; }

  function promoteKind(kind, name) {
    if (kind !== 'rect') return kind;
    if (name === 'empty' || name === 'panel' || name === 'button' || name === 'checkbox'
        || name === 'toggle' || name === 'slider' || name === 'bar' || name === 'field') return name;
    return kind;
  }

  function entIsEmpty(e) {
    if (e.kind && e.kind.indexOf('light_') === 0) return true;   // 3D lights: nothing to draw in 2D
    // navigation helpers: nothing to see in the game
    return e.kind === 'empty' || e.kind === 'nav_area' || e.kind === 'waypoint';
  }

  function entIsCamera(e) {
    return e.isCamera || e.kind === 'camera';
  }

  function entIsUi(e) {
    if (!e) return false;
    if (e.kind === 'label' || e.kind === 'ui_label') return true;
    if (e.kind === 'ui_panel' || e.kind === 'ui_button') return true;
    return uiName(e, 'panel') || uiName(e, 'button') || uiName(e, 'checkbox')
        || uiName(e, 'toggle') || uiName(e, 'slider') || uiName(e, 'bar') || uiName(e, 'field')
        || uiName(e, 'dropdown') || uiName(e, 'tabs') || uiName(e, 'slot') || uiName(e, 'radial');
  }

  function uiName(e, want) {
    if (!e) return false;
    return e.kind === want || e.kind === 'ui_' + want;
  }

  function ownsCaption(e) {
    return uiName(e, 'checkbox') || uiName(e, 'toggle') || uiName(e, 'slider') || uiName(e, 'field')
        || uiName(e, 'dropdown') || uiName(e, 'tabs') || uiName(e, 'slot') || uiName(e, 'radial');
  }

  function gameViewRect() {
    let gw = viewW;
    let gh = viewH;
    if (viewW * UI_CANVAS_H <= viewH * UI_CANVAS_W) {
      gh = Math.floor(viewW * UI_CANVAS_H / UI_CANVAS_W);
    } else {
      gw = Math.floor(viewH * UI_CANVAS_W / UI_CANVAS_H);
    }
    const gx = Math.floor((viewW - gw) / 2);
    const gy = Math.floor((viewH - gh) / 2);
    return { x: gx, y: gy, w: gw, h: gh };
  }

  function snapToMainCamera() {
    let cam = null;
    for (const e of entities) {
      if (e && e.active && entIsCamera(e)) { cam = e; break; }
    }
    const gv = gameViewRect();
    if (!cam) {
      camX = 0; camY = 0; camZoom = 1;
      return;
    }
    let ew = Math.max(4, cam.w);
    let eh = Math.max(4, cam.h);
    const zoomX = gv.w / ew;
    const zoomY = gv.h / eh;
    if (gv.w * eh <= gv.h * ew) {
      camZoom = zoomX;
      camX = cam.x;
      camY = cam.y + eh / 2 - gv.h / (2 * camZoom);
    } else {
      camZoom = zoomY;
      camX = cam.x + ew / 2 - gv.w / (2 * camZoom);
      camY = cam.y;
    }
    if (camZoom < 0.05) camZoom = 0.05;
  }

  // UI layout (same rules as host/ui_layout.inl): the canvas scales evenly
  // with the view's height (720 units tall); anchors say where extra width
  // goes; panels with a layout place their children; scroll panels clip.
  let uiVW = UI_CANVAS_W, uiVH = UI_CANVAS_H;

  function uiLayoutGameView() {
    const gv = gameViewRect();
    const s = Math.max(1e-4, gv.h / UI_CANVAS_H);
    uiCx = gv.x;
    uiCy = gv.y;
    uiScaleX = s;
    uiScaleY = s;
    uiVW = gv.w / s;
    uiVH = gv.h / s;
    uiLayoutAll();
  }

  function uiSlotOk(s) {
    return s >= 0 && s < entities.length && entities[s] && entities[s].active && entIsUi(entities[s]);
  }

  function uiInferAnchor(e, px, py, pw, ph) {
    const pick = (a, len, plen) => {
      if (plen <= 1) return 1;
      if (len >= plen * 0.9) return 3;
      const t = (a + len * 0.5) / plen;
      return t < 1 / 3 ? 0 : t > 2 / 3 ? 2 : 1;
    };
    if (e.uiAnchorX < 0) e.uiAnchorX = pick(e.x - px, e.w, pw);
    if (e.uiAnchorY < 0) e.uiAnchorY = pick(e.y - py, e.h, ph);
  }

  function uiAnchorAxis(anchor, a, n, P, PL, Q, QL) {
    const d = QL - PL;
    let oa = Q + (a - P), on = n;
    if (anchor === 1) oa += d * 0.5;
    else if (anchor === 2) oa += d;
    else if (anchor === 3) on = Math.max(0, n + d);
    return [oa, on];
  }

  function uiClipFromParent(e, p) {
    const r = e.ur, pr = p.ur;
    r.clipped = pr.clipped;
    r.cx = pr.cx; r.cy = pr.cy; r.cw = pr.cw; r.ch = pr.ch;
    if (p.uiScroll) {
      const x0 = Math.max(r.cx, pr.x), y0 = Math.max(r.cy, pr.y);
      const x1 = Math.min(r.cx + r.cw, pr.x + pr.w), y1 = Math.min(r.cy + r.ch, pr.y + pr.h);
      r.cx = x0; r.cy = y0; r.cw = Math.max(0, x1 - x0); r.ch = Math.max(0, y1 - y0);
      r.clipped = true;
    }
  }

  function uiChildren(p) {
    const out = [];
    for (let c = 0; c < entities.length; c++)
      if (uiSlotOk(c) && entities[c].parentSlot === p.slot) out.push(entities[c]);
    out.sort((a, b) => (a.z - b.z) || (a.slot - b.slot));
    return out;
  }

  function uiLayoutChildren(P) {
    const pr = P.ur;
    const kids = uiChildren(P);
    const pad = P.uiPad, gap = P.uiGap;
    const ix = pr.x + pad, iy = pr.y + pad;
    const iw = Math.max(0, pr.w - pad * 2), ih = Math.max(0, pr.h - pad * 2);
    const vis = kids.filter((c) => c.visible);
    const align = Math.max(0, Math.min(2, P.uiLayAlign));
    const placeCross = (start, avail, n) =>
      align === 0 ? start : align === 1 ? start + (avail - n) * 0.5 : start + avail - n;
    const boxes = [];
    if (P.uiLayout === 1 || P.uiLayout === 2) {
      const row = P.uiLayout === 1;
      let total = 0;
      vis.forEach((c, i) => { total += (row ? c.w : c.h) + (i ? gap : 0); });
      const mainAvail = row ? iw : ih;
      let cur = row ? ix : iy;
      if (!P.uiScroll && total < mainAvail)
        cur += align === 0 ? 0 : align === 1 ? (mainAvail - total) * 0.5 : mainAvail - total;
      for (const c of vis) {
        const b = {};
        if (row) {
          b.w = c.w; b.h = P.uiFill ? ih : c.h;
          b.x = cur; b.y = placeCross(iy, ih, b.h);
          cur += b.w + gap;
        } else {
          b.h = c.h; b.w = P.uiFill ? iw : c.w;
          b.y = cur; b.x = placeCross(ix, iw, b.w);
          cur += b.h + gap;
        }
        boxes.push(b);
      }
    } else {
      const cols = Math.max(1, P.uiCols);
      const cellW = (iw - gap * (cols - 1)) / cols;
      let y = iy;
      for (let i0 = 0; i0 < vis.length; i0 += cols) {
        const end = Math.min(vis.length, i0 + cols);
        let rowH = 0;
        for (let i = i0; i < end; i++) rowH = Math.max(rowH, vis[i].h);
        for (let i = i0; i < end; i++) {
          const c = vis[i];
          const b = {};
          b.w = P.uiFill ? cellW : Math.min(c.w, Math.max(cellW, 1));
          b.h = c.h;
          b.x = placeCross(ix + (i - i0) * (cellW + gap), cellW, b.w);
          b.y = y;
          boxes[i] = b;
        }
        y += rowH + gap;
      }
    }
    vis.forEach((c, i) => {
      const r = c.ur;
      r.x = boxes[i].x - P.scrollX; r.y = boxes[i].y - P.scrollY;
      r.w = boxes[i].w; r.h = boxes[i].h;
      r.laid = true;
      uiClipFromParent(c, P);
      r.state = 2;
    });
    for (const c of kids) {
      if (c.visible) continue;
      const r = c.ur;
      r.x = c.x; r.y = c.y; r.w = c.w; r.h = c.h;
      r.laid = true;
      uiClipFromParent(c, P);
      r.state = 2;
    }
  }

  function uiResolve(e) {
    const r = e.ur;
    if (r.state === 2) return;
    if (r.state === 1) {
      r.x = e.x; r.y = e.y; r.w = e.w; r.h = e.h; r.state = 2;
      return;
    }
    r.state = 1;
    let PX = 0, PY = 0, PW = UI_CANVAS_W, PH = UI_CANVAS_H;
    let QX = 0, QY = 0, QW = uiVW, QH = uiVH;
    const p = e.parentSlot;
    if (uiSlotOk(p) && p !== e.slot) {
      const pe = entities[p];
      uiResolve(pe);
      if (pe.uiLayout !== 0) {
        uiLayoutChildren(pe);
        if (r.state === 2) return;
      }
      PX = pe.x; PY = pe.y; PW = pe.w; PH = pe.h;
      QX = pe.ur.x - pe.scrollX; QY = pe.ur.y - pe.scrollY; QW = pe.ur.w; QH = pe.ur.h;
      uiClipFromParent(e, pe);
    } else {
      r.clipped = false;
      r.cx = -1e6; r.cy = -1e6; r.cw = 2e6; r.ch = 2e6;
    }
    if (e.uiAnchorX < 0 || e.uiAnchorY < 0) uiInferAnchor(e, PX, PY, PW, PH);
    [r.x, r.w] = uiAnchorAxis(e.uiAnchorX, e.x, e.w, PX, PW, QX, QW);
    [r.y, r.h] = uiAnchorAxis(e.uiAnchorY, e.y, e.h, PY, PH, QY, QH);
    r.laid = false;
    r.state = 2;
  }

  function uiScrollLimits(P) {
    const pr = P.ur;
    const pad = P.uiLayout ? P.uiPad : 0;
    let right = pr.x, bottom = pr.y;
    for (const c of entities) {
      if (!c || !uiSlotOk(c.slot) || c.parentSlot !== P.slot || !c.visible) continue;
      right = Math.max(right, c.ur.x + c.ur.w + P.scrollX);
      bottom = Math.max(bottom, c.ur.y + c.ur.h + P.scrollY);
    }
    return [Math.max(0, right + pad - (pr.x + pr.w)), Math.max(0, bottom + pad - (pr.y + pr.h))];
  }

  function uiResolveAll() {
    for (const e of entities)
      if (e) e.ur = { x: e.x, y: e.y, w: e.w, h: e.h, cx: -1e6, cy: -1e6, cw: 2e6, ch: 2e6, clipped: false, laid: false, state: 0 };
    for (const e of entities) if (e && uiSlotOk(e.slot)) uiResolve(e);
  }

  function uiLayoutAll() {
    uiResolveAll();
    for (const e of entities) {
      if (!e || !uiSlotOk(e.slot) || !e.uiScroll) continue;
      const [mx, my] = uiScrollLimits(e);
      const nx = Math.max(0, Math.min(mx, e.scrollX)), ny = Math.max(0, Math.min(my, e.scrollY));
      if (nx !== e.scrollX || ny !== e.scrollY) {
        e.scrollX = nx; e.scrollY = ny;
        uiResolveAll();
      }
    }
    uiMotionApply();
  }

  // The wheel turned over screen point (x, y): scroll the top scroll panel there.
  function uiScrollAt(x, y, notches) {
    const ux = (x - uiCx) / uiScaleX, uy = (y - uiCy) / uiScaleY;
    let best = null;
    for (const e of entities) {
      if (!e || !uiSlotOk(e.slot) || !e.uiScroll || !entShown(e) || !e.ur) continue;
      const r = e.ur;
      if (ux < r.x || uy < r.y || ux >= r.x + r.w || uy >= r.y + r.h) continue;
      if (r.clipped && (ux < r.cx || uy < r.cy || ux >= r.cx + r.cw || uy >= r.cy + r.ch)) continue;
      if (!best || e.z >= best.z) best = e;
    }
    if (!best) return false;
    const [mx, my] = uiScrollLimits(best);
    const step = 48 * -notches;
    if (best.uiLayout === 1 || (my <= 0 && mx > 0)) best.scrollX = Math.max(0, Math.min(mx, best.scrollX + step));
    else best.scrollY = Math.max(0, Math.min(my, best.scrollY + step));
    uiLayoutAll();
    return true;
  }

  // An element's rect on screen (resolved by the layout).
  function uiScreenRect(e) {
    const r = e.ur || { x: e.x, y: e.y, w: e.w, h: e.h };
    return { x: uiCx + r.x * uiScaleX, y: uiCy + r.y * uiScaleY, w: r.w * uiScaleX, h: r.h * uiScaleY };
  }
  // Its clip on screen, or null when it is not inside a scroll panel.
  function uiScreenClip(e) {
    const r = e.ur;
    if (!r || !r.clipped) return null;
    return { x: uiCx + r.cx * uiScaleX, y: uiCy + r.cy * uiScaleY, w: r.cw * uiScaleX, h: r.ch * uiScaleY };
  }
  function uiMouseIn(e) {
    const q = uiScreenRect(e);
    if (!(mouseX >= q.x && mouseY >= q.y && mouseX < q.x + q.w && mouseY < q.y + q.h)) return false;
    const c = uiScreenClip(e);
    return !c || (mouseX >= c.x && mouseY >= c.y && mouseX < c.x + c.w && mouseY < c.y + c.h);
  }

  function worldToScreenX(wx) {
    const gv = gameViewRect();
    return (wx - camX) * camZoom + gv.x;
  }
  function worldToScreenY(wy) {
    const gv = gameViewRect();
    return (wy - camY) * camZoom + gv.y;
  }
  function worldLen(wl) { return wl * camZoom; }
  function uiToScreenX(ux) { return uiCx + ux * uiScaleX; }
  function uiToScreenY(uy) { return uiCy + uy * uiScaleY; }
  function uiLenW(uw) { return uw * uiScaleX; }
  function uiLenH(uh) { return uh * uiScaleY; }

  function loadScene(data) {
    webParts.length = 0;
    entities = [];
    uiThemes = (data && Array.isArray(data.uiThemes)) ? data.uiThemes : [];
    idToSlot = new Map();
    if (!data || !data.entities) return;
    let slot = 0;
    for (const raw of data.entities) {
      const e = {
        active: true,
        slot,
        id: raw.id,
        name: raw.name || '',
        kind: promoteKind(raw.kind || 'rect', raw.name || ''),
        x: raw.x | 0, y: raw.y | 0,
        w: raw.w | 0, h: raw.h | 0,
        r: raw.r | 0, g: raw.g | 0, b: raw.b | 0,
        sprite: raw.sprite || '',
        text: raw.text || '',
        script: raw.script || '',
        parentId: raw.parentId | 0,
        parentSlot: -1,
        rot: raw.rot | 0,
        isCamera: !!raw.isCamera,
        visible: raw.visible !== 0 && raw.visible !== false,
        btnToggle: raw.btnToggle | 0,
        btnToggled: raw.btnToggled | 0,
        hoverCustom: raw.hoverCustom | 0,
        hoverR: raw.hoverR | 0, hoverG: raw.hoverG | 0, hoverB: raw.hoverB | 0,
        pressCustom: raw.pressCustom | 0,
        pressR: raw.pressR | 0, pressG: raw.pressG | 0, pressB: raw.pressB | 0,
        onCustom: raw.onCustom | 0,
        onR: raw.onR | 0, onG: raw.onG | 0, onB: raw.onB | 0,
        onHoverCustom: raw.onHoverCustom | 0,
        onHoverR: raw.onHoverR | 0, onHoverG: raw.onHoverG | 0, onHoverB: raw.onHoverB | 0,
        uiValue: Math.max(0, Math.min(100, raw.uiValue | 0)),
        fontPx: raw.fontPx | 0,
        fontOx: raw.fontOx | 0, fontOy: raw.fontOy | 0,
        uiRadius: raw.uiRadius === undefined ? -1 : (raw.uiRadius | 0),
        uiBorder: raw.uiBorder === undefined ? -1 : (raw.uiBorder | 0),
        uiAlign: Math.max(0, Math.min(8, raw.uiAlign | 0)),
        uiShadow: raw.uiShadow | 0,
        uiText: raw.uiText === undefined ? -1 : (raw.uiText | 0),
        uiAnchorX: raw.uiAnchorX === undefined ? -1 : Math.max(-1, Math.min(3, raw.uiAnchorX | 0)),
        uiAnchorY: raw.uiAnchorY === undefined ? -1 : Math.max(-1, Math.min(3, raw.uiAnchorY | 0)),
        uiLayout: Math.max(0, Math.min(3, raw.uiLayout | 0)),
        uiGap: raw.uiGap === undefined ? 8 : Math.max(0, raw.uiGap | 0),
        uiPad: raw.uiPad === undefined ? 8 : Math.max(0, raw.uiPad | 0),
        uiLayAlign: Math.max(0, Math.min(2, raw.uiLayAlign | 0)),
        uiCols: raw.uiCols === undefined ? 3 : Math.max(1, raw.uiCols | 0),
        uiFill: raw.uiFill ? 1 : 0,
        uiScroll: raw.uiScroll ? 1 : 0,
        scrollX: 0, scrollY: 0, ur: null,
        uiNine: raw.uiNine ? 1 : 0,
        uiNineL: raw.uiNineL | 0, uiNineR: raw.uiNineR | 0, uiNineT: raw.uiNineT | 0, uiNineB: raw.uiNineB | 0,
        uiGradDir: raw.uiGradDir === undefined ? -1 : (raw.uiGradDir | 0),
        uiGrad2: raw.uiGrad2 === undefined ? -1 : (raw.uiGrad2 | 0),
        uiTxtOutline: raw.uiTxtOutline === undefined ? -1 : (raw.uiTxtOutline | 0),
        uiTxtOutlineC: raw.uiTxtOutlineC === undefined ? -1 : (raw.uiTxtOutlineC | 0),
        uiTxtFx: raw.uiTxtFx === undefined ? -1 : (raw.uiTxtFx | 0),
        uiTxtFxC: raw.uiTxtFxC === undefined ? -1 : (raw.uiTxtFxC | 0),
        uiTxtFxSize: raw.uiTxtFxSize === undefined ? -1 : (raw.uiTxtFxSize | 0),
        uiGlow: raw.uiGlow === undefined ? -1 : (raw.uiGlow | 0),
        uiGlowC: raw.uiGlowC === undefined ? -1 : (raw.uiGlowC | 0),
        uiOwnFill: raw.uiOwnFill ? 1 : 0,
        uiTheme: raw.uiTheme || '',
        uiFont: raw.uiFont || '',
        uiInFx: Math.max(0, Math.min(7, raw.uiInFx | 0)),
        uiInMs: raw.uiInMs === undefined ? 250 : Math.max(0, raw.uiInMs | 0),
        uiInEase: raw.uiInEase === undefined ? 1 : (raw.uiInEase | 0),
        uiOutFx: raw.uiOutFx === undefined ? -1 : Math.max(-1, Math.min(7, raw.uiOutFx | 0)),
        uiOutMs: raw.uiOutMs === undefined ? 200 : Math.max(0, raw.uiOutMs | 0),
        uiOutEase: raw.uiOutEase === undefined ? 5 : (raw.uiOutEase | 0),
        uiAnimDist: raw.uiAnimDist === undefined ? 60 : Math.max(0, raw.uiAnimDist | 0),
        uiScreen: raw.uiScreen ? 1 : 0,
        uiClickAct: Math.max(0, Math.min(3, raw.uiClickAct | 0)),
        uiClickArg: raw.uiClickArg || '',
        uiFirstFocus: raw.uiFirstFocus || '',
        uiNav: [raw.uiNavU || '', raw.uiNavD || '', raw.uiNavL || '', raw.uiNavR || ''],
        uiDialog: raw.uiDialog ? 1 : 0,
        uiDisabled: raw.uiDisabled ? 1 : 0,
        uiOptions: raw.uiOptions || '',
        uiTooltip: raw.uiTooltip || '',
        uiImgHover: raw.uiImgHover || '', uiImgPress: raw.uiImgPress || '', uiImgOff: raw.uiImgOff || '',
        uiIcon: raw.uiIcon || '',
        uiItem: raw.uiItem || '', uiItemImg: raw.uiItemImg || '', uiItemName: raw.uiItemName || '',
        uiItemCount: Math.max(0, raw.uiItemCount | 0),
        uiStackMax: raw.uiStackMax > 0 ? raw.uiStackMax | 0 : 99,
        uiRadialKey: raw.uiRadialKey | 0,
        uiRadialPad: raw.uiRadialPad == null ? -1 : raw.uiRadialPad | 0,
        mo: null,
        z: raw.z | 0,
        sound: raw.sound || '',
        soundLoop: raw.soundLoop ? 1 : 0,
        soundRange: raw.soundRange > 0 ? raw.soundRange : 800,
        a: raw.a === undefined ? 255 : (raw.a | 0),
        emitRate: raw.emitRate === undefined ? 20 : (raw.emitRate | 0),
        emitLife: raw.emitLife === undefined ? 900 : (raw.emitLife | 0),
        emitSpeed: raw.emitSpeed === undefined ? 80 : (raw.emitSpeed | 0),
        emitSpread: raw.emitSpread === undefined ? 40 : (raw.emitSpread | 0),
        emitSize: raw.emitSize === undefined ? 28 : (raw.emitSize | 0),
        emitHD: raw.emitHD ? 1 : 0,
        emitAcc: 0,
        pixel: raw.pixel | 0,
        animFps: raw.animFps === undefined ? 12 : (raw.animFps | 0),
        animLoop: raw.animLoop === undefined ? 1 : (raw.animLoop ? 1 : 0),
        animCols: raw.animCols > 0 ? (raw.animCols | 0) : 1,
        animRows: raw.animRows > 0 ? (raw.animRows | 0) : 1,
        animFrames: raw.animFrames || '',
        animMotion: raw.animMotion || '',
        animHover: raw.animHover || '',
        react: 0,
        animTime: 0,
        img: null
      };
      entities[slot] = e;
      idToSlot.set(e.id, slot);
      slot++;
    }
    for (const e of entities) {
      if (!e) continue;
      if (e.parentId > 0 && idToSlot.has(e.parentId)) {
        e.parentSlot = idToSlot.get(e.parentId);
      }
    }
  }

  function animSequence(e) {
    const extra = String((e && e.animFrames) || '').trim();
    if (!extra) return [];
    return extra.split(';').map((s) => s.trim()).filter(Boolean);
  }

  function animPaths(e) {
    const list = [];
    if (!e) return list;
    if (e.sprite) list.push(String(e.sprite).replace(/\\/g, '/'));
    for (const p of [e.uiImgHover, e.uiImgPress, e.uiImgOff, e.uiIcon, e.uiItemImg]) if (p) list.push(String(p).replace(/\\/g, '/'));
    // pictures inside rich text: [img=coin.png]
    for (const src of [e.text, e.uiOptions, e.uiTooltip]) {
      const re = /\[img=([^\]]+)\]/gi;
      let m;
      while ((m = re.exec(String(src || '')))) list.push(m[1].trim().replace(/^"|"$/g, '').replace(/\\/g, '/'));
    }
    for (const part of animSequence(e)) {
      if (part.charAt(0) === '#') continue;
      list.push(part.replace(/\\/g, '/'));
    }
    return list;
  }

  function animTick() {
    for (const e of entities) {
      if (!e || !e.active || !(e.animFps > 0)) continue;
      e.animTime = (e.animTime || 0) + dtSeconds;
      if (e.animTime > 100000) e.animTime = 0;
    }
  }

  function animPlayback(e) {
    const seq = animSequence(e);
    const sprite = e && e.sprite ? String(e.sprite).replace(/\\/g, '/') : '';
    const anyCell = seq.some((t) => /^#\d+$/.test(t));
    if (anyCell) return seq;
    if (sprite && (seq.length === 0 || seq[0].replace(/\\/g, '/') !== sprite)) return [sprite].concat(seq);
    if (seq.length) return seq;
    return sprite ? [sprite] : [];
  }

  function drawAnimSprite(e, sx, sy, sw, sh) {
    const frames = animPlayback(e);
    const cols = Math.max(1, e.animCols | 0);
    const rows = Math.max(1, e.animRows | 0);
    const custom = String((e && e.animFrames) || '').trim().length > 0;
    const sheet = !custom && !!e.sprite && cols * rows > 1;
    const n = sheet ? cols * rows : frames.length;
    if (n < 1) return false;
    let idx = 0;
    if ((e.animFps | 0) > 0 && n > 1) {
      idx = Math.floor((e.animTime || 0) * e.animFps);
      if (e.animLoop) idx = ((idx % n) + n) % n;
      else idx = Math.max(0, Math.min(n - 1, idx));
    }
    let path = e.sprite ? String(e.sprite).replace(/\\/g, '/') : '';
    let cell = -1;
    if (custom || !sheet) {
      const tok = frames[idx] || '';
      if (/^#\d+$/.test(tok)) cell = parseInt(tok.slice(1), 10) || 0;
      else path = tok.replace(/\\/g, '/');
    } else if (sheet) cell = idx;
    const img = (path && images.get(path)) || e.img;
    if (!img || !img.width) return false;
    ctx.save();
    ctx.imageSmoothingEnabled = (e.pixel | 0) !== 1;
    let srcX = 0, srcY = 0, srcW = img.width, srcH = img.height;
    if (cell >= 0) {
      const cw = Math.floor(img.width / cols);
      const ch = Math.floor(img.height / rows);
      if (cw > 0 && ch > 0 && cell < cols * rows) {
        srcX = (cell % cols) * cw;
        srcY = Math.floor(cell / cols) * ch;
        srcW = cw;
        srcH = ch;
      }
    }
    if (e.rot) {
      ctx.translate(sx + sw / 2, sy + sh / 2);
      ctx.rotate(e.rot * Math.PI / 180);
      ctx.drawImage(img, srcX, srcY, srcW, srcH, -sw / 2, -sh / 2, sw, sh);
    } else {
      ctx.drawImage(img, srcX, srcY, srcW, srcH, sx, sy, sw, sh);
    }
    ctx.restore();
    return true;
  }

  async function preloadImages() {
    const pending = [];
    const want = new Set();
    for (const e of entities) {
      if (!e) continue;
      for (const path of animPaths(e)) want.add(path);
    }
    for (const path of want) {
      if (images.has(path)) continue;
      pending.push(new Promise((resolve) => {
        const img = new Image();
        img.onload = () => { images.set(path, img); resolve(); };
        img.onerror = () => { console.warn('[web] missing image:', path); resolve(); };
        img.src = path;
      }));
    }
    await Promise.all(pending);
    for (const e of entities) {
      if (!e || !e.sprite) continue;
      const path = String(e.sprite).replace(/\\/g, '/');
      if (images.has(path)) e.img = images.get(path);
    }
  }

  const FONT_FACE = '"Eyescire UI", Roboto, "Segoe UI", system-ui, -apple-system, "Helvetica Neue", Arial, sans-serif';

  // ---- Looks (same rules as host/ui_style.inl) ---------------------------
  // Themes: v = [panel, button, accent, track, text, radius, border, border
  // color, gradient dir, gradient shade, text outline, outline color, text
  // effect, effect color, effect size, box glow, glow color]; font = path.
  let uiThemes = [];
  const fontFamilies = new Map();   // font file path -> loaded family name

  function unpackRgb(c) { return [(c >> 16) & 255, (c >> 8) & 255, c & 255]; }
  function packRgb(r, g, b) { return (clampCh(r) << 16) | (clampCh(g) << 8) | clampCh(b); }
  function themeIndex(name) {
    for (let i = 0; i < uiThemes.length; i++) if (uiThemes[i].name === name) return i;
    return -1;
  }
  function themeOf(e) {
    let cur = e, guard = 0;
    while (cur && guard++ < 64) {
      const n = cur.uiTheme || '';
      if (n === '-') return -1;
      if (n) return themeIndex(n);
      cur = cur.parentSlot >= 0 ? entities[cur.parentSlot] : null;
    }
    return -1;
  }
  function styleRole(e) {
    const k = e.kind;
    const is = (n) => k === n || k === 'ui_' + n;
    if (k === 'label' || k === 'ui_label') return 4;
    if (is('panel')) return 1;
    if (is('button')) return 2;
    if (is('bar') || is('slider') || is('checkbox') || is('toggle') || is('field')
        || is('dropdown') || is('tabs') || is('slot') || is('radial')) return 3;
    return 0;
  }
  function baseRgb(e) {
    if (e.uiOwnFill) return [e.r, e.g, e.b];
    const role = styleRole(e);
    const t = role ? themeOf(e) : -1;
    if (t < 0) return [e.r, e.g, e.b];
    const v = uiThemes[t].v;
    return unpackRgb(role === 1 ? v[0] : role === 2 ? v[1] : role === 3 ? v[2] : v[4]);
  }
  function pickStyle(own, t, field) {
    if (own >= 0) return own;
    if (t >= 0) return uiThemes[t].v[field];
    return -1;
  }
  // which: as engine_ui_style (0 fill .. 15 theme index)
  function uiStyle(e, which) {
    const t = themeOf(e);
    switch (which) {
      case 0: { const c = baseRgb(e); return packRgb(c[0], c[1], c[2]); }
      case 1: return pickStyle(e.uiText == null ? -1 : e.uiText, t, 4);
      case 2: return pickStyle(e.uiRadius == null ? -1 : e.uiRadius, t, 5);
      case 3: return pickStyle(e.uiBorder == null ? -1 : e.uiBorder, t, 6);
      case 4: return t >= 0 ? uiThemes[t].v[7] : -1;
      case 5: return t >= 0 ? uiThemes[t].v[3] : -1;
      case 6: return Math.max(0, pickStyle(e.uiGradDir, t, 8));
      case 7: {
        if (e.uiGrad2 >= 0) return e.uiGrad2;
        const c = baseRgb(e);
        let shade = (e.uiGradDir < 0 && t >= 0) ? uiThemes[t].v[9] : -14;
        if (!shade) shade = -14;
        const sh = (x) => shade < 0 ? x + Math.trunc(x * shade / 100) : x + Math.trunc((255 - x) * shade / 100);
        return packRgb(sh(c[0]), sh(c[1]), sh(c[2]));
      }
      case 8: return Math.max(0, pickStyle(e.uiTxtOutline, t, 10));
      case 9: return Math.max(0, pickStyle(e.uiTxtOutlineC, t, 11));
      case 10: return Math.max(0, pickStyle(e.uiTxtFx, t, 12));
      case 11: return Math.max(0, pickStyle(e.uiTxtFxC, t, 13));
      case 12: { const v = pickStyle(e.uiTxtFxSize, t, 14); return v < 0 ? 6 : v; }
      case 13: return Math.max(0, pickStyle(e.uiGlow, t, 15));
      case 14: { const v = pickStyle(e.uiGlowC, t, 16); return v >= 0 ? v : uiStyle(e, 0); }
      case 15: return t;
      default: return -1;
    }
  }
  function isFontPath(p) { return /\.(ttf|otf)$/i.test(String(p || '')); }
  function styleFontPath(e) {
    if (e.uiFont) return e.uiFont === '-' ? '' : e.uiFont;
    if ((e.kind === 'label' || e.kind === 'ui_label') && isFontPath(e.sprite)) return e.sprite;
    const t = themeOf(e);
    return t >= 0 ? (uiThemes[t].font || '') : '';
  }
  async function preloadFonts() {
    const want = new Set();
    for (const t of uiThemes) if (t.font) want.add(t.font);
    for (const e of entities) {
      if (!e) continue;
      if (e.uiFont && e.uiFont !== '-') want.add(e.uiFont);
      if (isFontPath(e.sprite)) want.add(e.sprite);
    }
    let n = 0;
    const jobs = [];
    // the built-in face: Roboto, shipped in fonts/ (else the system's sans)
    if (typeof FontFace !== 'undefined') {
      for (const [file, weight] of [['Regular', '400'], ['Medium', '600']]) {
        const face = new FontFace('Eyescire UI', 'url("fonts/Roboto-' + file + '.ttf")', { weight });
        jobs.push(face.load().then((f) => { document.fonts.add(f); builtinReady = true; })
          .catch(() => console.warn('[web] missing font: fonts/Roboto-' + file + '.ttf')));
      }
    }
    for (const raw of want) {
      const path = String(raw).replace(/\\/g, '/');
      const fam = 'EyescireFont' + (n++);
      if (typeof FontFace === 'undefined') break;
      const face = new FontFace(fam, 'url("' + encodeURI(path) + '")');
      jobs.push(face.load().then((f) => { document.fonts.add(f); fontFamilies.set(raw, fam); })
        .catch(() => console.warn('[web] missing font:', path)));
    }
    await Promise.all(jobs);
  }

  // The element being drawn: its font and text effects (screen px).
  let tStyle = { face: FONT_FACE, outline: 0, oc: '#000', mode: 0, fc: '#000', size: 0, pad: 0 };
  function hexRgb(c) { const v = unpackRgb(c); return rgb(v[0], v[1], v[2]); }
  function textStyleBegin(e) {
    const fp = styleFontPath(e);
    const fam = fp ? fontFamilies.get(fp) : null;
    const px = (v) => v > 0 ? Math.max(1, Math.round(v * uiScaleY)) : 0;
    const ol = px(uiStyle(e, 8));
    const mode = uiStyle(e, 10);
    const size = px(uiStyle(e, 12));
    richOn = true;
    tStyle = {
      face: fam ? '"' + fam + '", ' + FONT_FACE : FONT_FACE,
      outline: ol, oc: hexRgb(uiStyle(e, 9)),
      mode, fc: hexRgb(uiStyle(e, 11)), size,
      pad: ol + (mode > 0 ? size * 2 + 2 : 0),
    };
  }
  function textStyleEnd() {
    tStyle = { face: FONT_FACE, outline: 0, oc: '#000', mode: 0, fc: '#000', size: 0, pad: 0 };
    richOn = false;
  }

  // ---- Rich text: [b] [i] [color=..] [size=N] [img=..] in game UI words ----
  let richOn = false, richBusy = false;
  const RICH_COLORS = {
    white: [255, 255, 255], black: [0, 0, 0], red: [240, 80, 80], green: [90, 210, 120],
    blue: [90, 150, 255], yellow: [255, 214, 70], orange: [255, 160, 60], purple: [180, 120, 255],
    pink: [255, 130, 190], gray: [150, 156, 168], grey: [150, 156, 168], cyan: [80, 220, 230],
    gold: [255, 200, 60], lime: [170, 240, 80], brown: [170, 110, 60], silver: [200, 204, 212],
  };
  function richColor(v) {
    v = String(v).trim().replace(/^["']|["']$/g, '').toLowerCase();
    if (v[0] === '#') {
      const h = v.slice(1);
      if (!/^[0-9a-f]+$/.test(h)) return null;
      if (h.length === 3) return rgb(parseInt(h[0], 16) * 17, parseInt(h[1], 16) * 17, parseInt(h[2], 16) * 17);
      if (h.length === 6) return rgb(parseInt(h.slice(0, 2), 16), parseInt(h.slice(2, 4), 16), parseInt(h.slice(4, 6), 16));
      return null;
    }
    const c = RICH_COLORS[v];
    return c ? rgb(c[0], c[1], c[2]) : null;
  }
  // Runs of words with their own look. null when there is no known marker.
  function richParse(text, color, px, weight) {
    const toks = [];
    const base = { bold: 0, italic: 0, color, px };
    let cur = { ...base }, bd = 0, it = 0, any = false, buf = '', kind = -1;
    const colors = [], sizes = [];
    const flush = () => { if (buf) toks.push({ k: kind, t: buf, ...cur, weight }); buf = ''; };
    const add = (c, k) => { if (k !== kind) flush(); kind = k; buf += c; };
    const str = String(text || '');
    for (let i = 0; i < str.length;) {
      const c = str[i];
      if (c === '[') {
        if (str[i + 1] === '[') { add('[', 0); i += 2; continue; }
        const e = str.indexOf(']', i + 1);
        if (e > 0 && e - i < 260) {
          const tag = str.slice(i + 1, e);
          const eq = tag.indexOf('=');
          const name = (eq >= 0 ? tag.slice(0, eq) : tag).trim().toLowerCase();
          const val = eq >= 0 ? tag.slice(eq + 1) : '';
          let ok = true, col = null, n = 0;
          if (name === 'b' && eq < 0) { flush(); bd++; }
          else if (name === '/b') { flush(); bd = Math.max(0, bd - 1); }
          else if (name === 'i' && eq < 0) { flush(); it++; }
          else if (name === '/i') { flush(); it = Math.max(0, it - 1); }
          else if (name === 'color' && (col = richColor(val))) { flush(); colors.push(cur.color); cur.color = col; }
          else if (name === '/color') { flush(); if (colors.length) cur.color = colors.pop(); }
          else if (name === 'size' && (n = parseInt(val, 10)) > 0) { flush(); sizes.push(cur.px); cur.px = Math.max(6, Math.min(160, Math.round(n * uiScaleY))); }
          else if (name === '/size') { flush(); if (sizes.length) cur.px = sizes.pop(); }
          else if (name === 'img' && val.trim()) { flush(); toks.push({ k: 3, t: val.trim().replace(/^"|"$/g, ''), ...cur, weight }); }
          else ok = false;
          if (ok) {
            any = true; kind = -1;
            cur.bold = bd > 0 ? 1 : 0;
            cur.italic = it > 0 ? 1 : 0;
            i = e + 1;
            continue;
          }
        }
      }
      if (c === '\n') { flush(); kind = -1; toks.push({ k: 2, t: '', ...cur, weight }); i++; continue; }
      if (c === '\r') { i++; continue; }
      add(c === '\t' ? ' ' : c, (c === ' ' || c === '\t') ? 1 : 0);
      i++;
    }
    flush();
    return any ? toks : null;
  }
  function richFont(t) {
    const w = t.bold ? '700 ' : (t.weight ? t.weight + ' ' : '');
    ctx.font = (t.italic ? 'italic ' : '') + w + t.px + 'px ' + tStyle.face;
  }
  function richMetrics(t) {
    const keepBase = ctx.textBaseline;
    ctx.textBaseline = 'alphabetic';
    const m = ctx.measureText('Hg');
    ctx.textBaseline = keepBase;
    const asc = m.fontBoundingBoxAscent || t.px * 0.8;
    const desc = m.fontBoundingBoxDescent || t.px * 0.22;
    return [asc, desc];
  }
  function richLayout(toks, maxw, base) {
    for (const t of toks) {
      richFont(t);
      const [asc, desc] = richMetrics(t);
      if (t.k === 3) {
        const img = images.get(relImg(t.t));
        const h = Math.max(6, t.px * 1.2);
        const w = img && img.width && img.height ? h * img.width / img.height : h;
        t.img = img; t.ih = h; t.iw = w;
        t.w = w + Math.max(1, t.px / 8);
        t.asc = Math.max(asc, t.px * 0.35 + h / 2);
        t.desc = Math.max(desc, h - (t.px * 0.35 + h / 2));
        continue;
      }
      t.asc = asc; t.desc = desc;
      t.w = (t.k === 0 || t.k === 1) ? ctx.measureText(t.t).width : 0;
    }
    richFont(base);
    const [basc, bdesc] = richMetrics(base);
    const lines = [];
    let ln = { a: 0, b: 0, w: 0, asc: 0, desc: 0 }, x = 0;
    const finish = (end) => {
      ln.b = end;
      if (!ln.asc && !ln.desc) { ln.asc = basc; ln.desc = bdesc; }
      lines.push(ln);
      ln = { a: end, b: end, w: 0, asc: 0, desc: 0 };
      x = 0;
    };
    for (let i = 0; i < toks.length; i++) {
      const t = toks[i];
      if (t.k === 2) { finish(i); ln.a = i + 1; continue; }
      if (t.k === 1) { if (x === 0) { if (ln.a === i) ln.a = i + 1; continue; } x += t.w; continue; }
      const start = i === 0 || toks[i - 1].k === 1 || toks[i - 1].k === 2;
      if (start && maxw > 0 && x > 0) {
        let gw = 0;
        for (let j = i; j < toks.length && (toks[j].k === 0 || toks[j].k === 3); j++) gw += toks[j].w;
        if (x + gw > maxw) { finish(i); ln.a = i; }
      }
      x += t.w;
      ln.w = Math.max(ln.w, x);
      ln.asc = Math.max(ln.asc, t.asc);
      ln.desc = Math.max(ln.desc, t.desc);
    }
    finish(toks.length);
    return lines;
  }
  function richDraw(toks, lines, x, y, w, ha) {
    richBusy = true;
    ctx.save();
    ctx.textAlign = 'left';
    ctx.textBaseline = 'alphabetic';
    let ty = y;
    for (const l of lines) {
      let cx = x;
      if (ha === 1) cx = x + (w - l.w) / 2;
      else if (ha === 2) cx = x + w - l.w;
      const lx = cx, by = ty + l.asc;
      for (let i = l.a; i < l.b; i++) {
        const t = toks[i];
        if (t.k === 2) continue;
        if (t.k === 1) { if (cx !== lx) cx += t.w; continue; }
        if (t.k === 3) {
          if (t.img && t.img.width) ctx.drawImage(t.img, cx, by - t.px * 0.35 - t.ih / 2, t.iw, t.ih);
          cx += t.w;
          continue;
        }
        richFont(t);
        fxText(t.t, cx, by, t.color);
        cx += t.w;
      }
      ty += l.asc + l.desc;
    }
    ctx.restore();
    richBusy = false;
  }
  function fontParts() {
    const f = ctx.font;
    const m = /(\d+(?:\.\d+)?)px/.exec(f);
    const wm = /\b(500|600|700|800|900|bold)\b/.exec(f);
    return { px: m ? parseFloat(m[1]) : 14, weight: wm ? (wm[1] === 'bold' ? '700' : wm[1]) : '' };
  }
  // Laid-out words with markers (null when there are none), for boxes that size to their words.
  function richBlock(text, color, px, maxw) {
    if (!richOn || String(text || '').indexOf('[') < 0) return null;
    const keep = ctx.font;
    const toks = richParse(text, color, px, '');
    if (!toks) return null;
    const lines = richLayout(toks, maxw, { bold: 0, italic: 0, color, px, weight: '' });
    ctx.font = keep;
    let w = 0, h = 0;
    for (const l of lines) { w = Math.max(w, l.w); h += l.asc + l.desc; }
    return { toks, lines, w, h };
  }
  // A box of words with markers; false when there are none.
  function richBox(text, x, y, w, h, px, color, ha, va, weight, wrap) {
    const toks = richParse(text, color, px, weight);
    if (!toks) return false;
    const base = { bold: 0, italic: 0, color, px, weight };
    const lines = richLayout(toks, wrap ? w : 0, base);
    let total = 0;
    for (const l of lines) total += l.asc + l.desc;
    let ty = y;
    if (va === 1 && total < h) ty = y + (h - total) / 2;
    else if (va === 2 && total < h) ty = y + h - total;
    richDraw(toks, lines, x, ty, w, ha);
    return true;
  }
  // The canvas sets Roboto a little high on 'top' and 'middle': how far down it
  // goes to sit centered, as on desktop.
  let builtinReady = false;
  function builtinDrop() {
    if (!builtinReady || ctx.font.indexOf('Eyescire UI') < 0) return 0;
    if (ctx.textBaseline !== 'top' && ctx.textBaseline !== 'middle') return 0;
    return Math.round(fontParts().px * 0.14);
  }
  // fillText with the current element's outline / shadow / glow under it.
  function fxText(str, x, y, color) {
    if (richOn && !richBusy && String(str).indexOf('[') >= 0) {
      const fp = fontParts();
      const toks = richParse(str, color, fp.px, fp.weight);
      if (toks) {
        const keep = ctx.font;
        const lines = richLayout(toks, 0, { bold: 0, italic: 0, color, px: fp.px, weight: fp.weight });
        ctx.font = keep;
        const lw = lines.reduce((m, l) => Math.max(m, l.w), 0);
        const lh = lines.reduce((m, l) => m + l.asc + l.desc, 0);
        let lx = x;
        if (ctx.textAlign === 'center') lx = x - lw / 2;
        else if (ctx.textAlign === 'right' || ctx.textAlign === 'end') lx = x - lw;
        let ty = y;
        if (ctx.textBaseline === 'middle') ty = y - lh / 2;
        else if (ctx.textBaseline === 'alphabetic' || ctx.textBaseline === 'bottom') ty = y - (lines[0] ? lines[0].asc : fp.px);
        richDraw(toks, lines, lx, ty, lw, 0);
        ctx.font = keep;
        return;
      }
    }
    y += builtinDrop();
    const T = tStyle;
    if (T.mode > 0) {
      ctx.save();
      ctx.shadowColor = T.fc;
      ctx.shadowBlur = T.mode === 2 ? T.size * 2 : T.size;
      const off = T.mode === 1 ? Math.max(1, Math.trunc(T.size / 3)) : 0;
      ctx.shadowOffsetX = off;
      ctx.shadowOffsetY = off;
      ctx.globalAlpha *= T.mode === 1 ? 0.6 : 0.95;
      const passes = 1;
      for (let i = 0; i < passes; i++) {
        if (T.outline > 0) {
          ctx.lineJoin = 'round';
          ctx.lineWidth = T.outline * 2;
          ctx.strokeStyle = T.oc;
          ctx.strokeText(str, x, y);
        } else {
          ctx.fillStyle = color;
          ctx.fillText(str, x, y);
        }
      }
      ctx.restore();
    }
    if (T.outline > 0) {
      ctx.save();
      ctx.lineJoin = 'round';
      ctx.lineWidth = T.outline * 2;
      ctx.strokeStyle = T.oc;
      ctx.strokeText(str, x, y);
      ctx.restore();
    }
    ctx.fillStyle = color;
    ctx.fillText(str, x, y);
  }
  function trackRgb(e, def) {
    const c = uiStyle(e, 5);
    return c < 0 ? def : hexRgb(c);
  }
  function accentRgb(e) {
    const c = baseRgb(e);
    return rgb(c[0], c[1], c[2]);
  }
  // A soft halo around a rounded rect (drawn under the element).
  function drawGlow(e, sx, sy, sw, sh, rad) {
    const g = uiStyle(e, 13);
    if (g <= 0) return;
    const size = Math.max(1, g * uiScaleY);
    ctx.save();
    ctx.globalAlpha = uiAlphaMul * (0.55 * Math.max(0, Math.min(1, (e.a == null ? 255 : e.a) / 255)));
    ctx.shadowColor = hexRgb(uiStyle(e, 14));
    ctx.shadowBlur = size * 1.6;
    ctx.fillStyle = hexRgb(uiStyle(e, 14));
    roundRectPath(sx, sy, sw, sh, rad);
    ctx.fill();
    ctx.restore();
  }
  // The element's picture cut in nine; corners keep their size.
  function drawNine(e, sx, sy, sw, sh) {
    const img = e.img;
    if (!img || !img.width) return false;
    const iw = img.width, ih = img.height;
    const l = Math.max(0, Math.min(iw, e.uiNineL)), r = Math.max(0, Math.min(iw - l, e.uiNineR));
    const t = Math.max(0, Math.min(ih, e.uiNineT)), b = Math.max(0, Math.min(ih - t, e.uiNineB));
    let dl = l * uiScaleY, dr = r * uiScaleY, dt = t * uiScaleY, db = b * uiScaleY;
    if (dl + dr > sw) { const f = sw / (dl + dr); dl *= f; dr *= f; }
    if (dt + db > sh) { const f = sh / (dt + db); dt *= f; db *= f; }
    const X = [sx, sx + dl, sx + sw - dr, sx + sw], Y = [sy, sy + dt, sy + sh - db, sy + sh];
    const SX = [0, l, iw - r, iw], SY = [0, t, ih - b, ih];
    ctx.save();
    ctx.globalAlpha = uiAlphaMul * (Math.max(0, Math.min(1, (e.a == null ? 255 : e.a) / 255)));
    ctx.imageSmoothingEnabled = !e.pixel;
    for (let j = 0; j < 3; j++) {
      for (let i = 0; i < 3; i++) {
        const dw = X[i + 1] - X[i], dh = Y[j + 1] - Y[j];
        const swp = SX[i + 1] - SX[i], shp = SY[j + 1] - SY[j];
        if (dw <= 0 || dh <= 0 || swp <= 0 || shp <= 0) continue;
        ctx.drawImage(img, SX[i], SY[j], swp, shp, X[i], Y[j], dw, dh);
      }
    }
    ctx.restore();
    return true;
  }
  function gradientStyle(x, y, w, h, c1, c2, dir) {
    const g = dir === 1 ? ctx.createLinearGradient(x, y, x, y + h)
      : dir === 2 ? ctx.createLinearGradient(x, y, x + w, y)
        : ctx.createLinearGradient(x, y, x + w, y + h);
    g.addColorStop(0, c1);
    g.addColorStop(1, c2);
    return g;
  }

  function clampFont(px) {
    if (px < 6) return 6;
    if (px > 512) return 512;
    return px;
  }
  function fitFontPx(px, sw, text, pad) {
    px = clampFont(Math.round(px));
    if (!text) return px;
    ctx.font = px + 'px ' + FONT_FACE;
    const tw = ctx.measureText(text).width;
    const room = Math.max(8, sw - pad);
    if (tw > room && tw > 0) px = clampFont(Math.floor(px * room / tw));
    return px;
  }
  function labelFontPx(sh) { return clampFont(Math.round(sh)); }
  function rectTextFontPx(sh) { return clampFont(Math.round(sh * 0.44)); }
  function textFontPx(e, sh, label) {
    const stored = e && e.fontPx | 0;
    if (stored > 0) return clampFont(Math.round(stored * uiScaleY));
    return label ? labelFontPx(sh) : rectTextFontPx(sh);
  }
  function uiHa(e) { return ((e && e.uiAlign) || 0) % 3; }
  function uiVa(e) { return Math.floor(((e && e.uiAlign) || 0) / 3); }
  function uiTextRgb(e, fallback) {
    const c = e ? uiStyle(e, 1) : -1;
    if (c < 0) return fallback;
    return [(c >> 16) & 255, (c >> 8) & 255, c & 255];
  }
  function uiRadius(e, sw, sh, auto) {
    const own = e ? uiStyle(e, 2) : -1;
    if (own < 0) return auto;
    let rad = own * uiScaleY;
    if (rad < 0) rad = 0;
    if (sh > 0 && rad * 2 > sh) rad = sh / 2;
    if (sw > 0 && rad * 2 > sw) rad = sw / 2;
    return rad;
  }

  // free: a label, which has no box to see, so its words run past the edge
  // instead of being cut when the element is too short
  function fillTextBox(text, sx, sy, sw, sh, px, color, ox, oy, ha, va, strong, free) {
    ox = ox || 0;
    oy = oy || 0;
    ha = ha || 0;
    va = va || 0;
    ctx.save();
    ctx.beginPath();
    const P = tStyle.pad;
    if (free) {
      const left = (ha === 0 && va === 0 && ox < 0) ? ox : 0;
      ctx.rect(sx + left - P, sy - 4096, sw - left + P * 2, sh + 8192);
    } else ctx.rect(sx - P, sy - P, sw + P * 2, sh + P * 2);
    ctx.clip();
    ctx.fillStyle = color;
    // captions use the semibold cut, as the desktop player does (built-in face only)
    ctx.font = (strong && tStyle.face === FONT_FACE ? '600 ' : '') + px + 'px ' + tStyle.face;
    ctx.textAlign = 'left';
    ctx.textBaseline = 'top';
    const wrap = (ha === 0 && va === 0) ? Math.max(1, sw - ox) : Math.max(1, sw);
    if (richOn && String(text || '').indexOf('[') >= 0) {
      const weight = strong && tStyle.face === FONT_FACE ? '600' : '';
      const plain = ha === 0 && va === 0;
      if (richBox(text, sx + (plain ? ox : 0), sy + (plain ? oy : 0), wrap, sh, px, color, ha, va, weight, true)) {
        ctx.restore();
        return;
      }
    }
    const words = String(text || '').split(' ');
    const lines = [];
    let line = '';
    for (let i = 0; i < words.length; i++) {
      const word = words[i];
      const test = line ? line + ' ' + word : word;
      if (line && ctx.measureText(test).width > wrap) {
        lines.push(line);
        line = word;
      } else line = test;
    }
    if (line) lines.push(line);
    const lh = px + 2;
    const block = lines.length * lh;
    let y = sy + (ha === 0 && va === 0 ? oy : 0);
    if (!(ha === 0 && va === 0)) {
      if (va === 1 && (free || block < sh)) y = sy + (sh - block) / 2;
      if (va === 2 && (free || block < sh)) y = sy + sh - block;
    }
    let x = sx + (ha === 0 && va === 0 ? ox : 0);
    ctx.textAlign = 'left';
    if (ha === 1) { ctx.textAlign = 'center'; x = sx + sw / 2; }
    if (ha === 2) { ctx.textAlign = 'right'; x = sx + sw; }
    for (let i = 0; i < lines.length; i++) {
      if (!free && y > sy + sh) break;
      fxText(lines[i], x, y, color);
      y += lh;
    }
    ctx.restore();
  }

  function entIsButton(e) {
    return e.kind === 'button' || e.kind === 'ui_button';
  }

  function roundRectPath(x, y, w, h, r) {
    ctx.beginPath();
    ctx.moveTo(x + r, y);
    ctx.arcTo(x + w, y, x + w, y + h, r);
    ctx.arcTo(x + w, y + h, x, y + h, r);
    ctx.arcTo(x, y + h, x, y, r);
    ctx.arcTo(x, y, x + w, y, r);
    ctx.closePath();
  }

  // Mirrors ui_draw_box in engine/ui.nxa: NexaC std/ui "modern" panels and
  // buttons -- rounded, a soft drop shadow, a hairline edge on panels.
  function clampCh(v) { return Math.max(0, Math.min(255, v | 0)); }

  function buttonDark(r, g, b) { return r * 299 + g * 587 + b * 114 < 80 * 1000; }

  function resolvedTint(e, which) {
    if (which === 2) {
      if (e.onCustom) return [e.onR, e.onG, e.onB];
      return [clampCh(e.r + 36), clampCh(e.g + 36), clampCh(e.b + 36)];
    }
    if (which === 3) {
      const on = resolvedTint(e, 2);
      if (e.onHoverCustom) return [e.onHoverR, e.onHoverG, e.onHoverB];
      return [clampCh(on[0] - 36), clampCh(on[1] - 36), clampCh(on[2] - 36)];
    }
    if (which === 1 && e.pressCustom) return [e.pressR, e.pressG, e.pressB];
    if (which === 0 && e.hoverCustom) return [e.hoverR, e.hoverG, e.hoverB];
    let amt = which === 1 ? 56 : 36;
    if (buttonDark(e.r, e.g, e.b)) amt = which === 1 ? -10 : -24;  // dark buttons light up
    return [clampCh(e.r - amt), clampCh(e.g - amt), clampCh(e.b - amt)];
  }

  function buttonFill(e, sx, sy, sw, sh) {
    const base = baseRgb(e);
    let c = base;
    if (!entIsButton(e)) return c;
    if (base[0] !== e.r || base[1] !== e.g || base[2] !== e.b) e = Object.assign({}, e, { r: base[0], g: base[1], b: base[2] });
    const over = (mouseX >= sx && mouseY >= sy && mouseX < sx + sw && mouseY < sy + sh && !uiBlocked(e)) || (navShown && navFocus === e.slot);
    if (e.btnToggle && e.btnToggled) c = resolvedTint(e, 2);
    if (over && mouseDown) {
      if (e.pressCustom) c = [e.pressR, e.pressG, e.pressB];
      else { const d = buttonDark(c[0], c[1], c[2]) ? -10 : 28; c = [clampCh(c[0] - d), clampCh(c[1] - d), clampCh(c[2] - d)]; }
    } else if (over) {
      c = resolvedTint(e, e.btnToggle && e.btnToggled ? 3 : 0);
    }
    return c;
  }

  function pollButtons() {
    clickEaten = false;
    widgetsTick();
    if (qdPoll(padNavPeek())) return;
    if (radialPoll()) return;
    navTick();
    if (ddPoll()) return;
    if (slotsPoll()) { clickEaten = true; return; }
    if (!mousePressed) return;
    if (widgetClick()) { clickEaten = true; return; }
    let hit = null;
    for (const e of entitiesByDepth()) {
      if (!e || !e.active || !entShown(e) || !entIsButton(e)) continue;
      if (uiMouseIn(e)) hit = e;
    }
    if (hit && !uiBlocked(hit)) pressButton(hit);
  }
  function pressButton(e) {
    if (e.btnToggle) e.btnToggled = e.btnToggled ? 0 : 1;
    clickAction(e);
  }

  function overUi(e) {
    return uiMouseIn(e);
  }

  function setSliderFromMouse(e) {
    const q = uiScreenRect(e);
    const L = sliderLayout(e, q.x, q.y, q.w, q.h);
    let t = (mouseX - L.tx) / Math.max(1, L.tw);
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    e.uiValue = Math.max(0, Math.min(100, Math.round(t * 100)));
  }

  function pollWidgets() {
    if (uiDrag >= 0) {
      const e = entities[uiDrag];
      if (mouseDown && e && e.active) setSliderFromMouse(e);
      else uiDrag = -1;
    }
    if (!mousePressed || clickEaten || qd) return;
    let field = -1, flip = -1, slider = -1;
    for (let i = 0; i < entities.length; i++) {
      const e = entities[i];
      if (!e || !e.active || !entShown(e) || !overUi(e) || uiBlocked(e)) continue;
      if (uiName(e, 'field')) field = i;
      if (uiName(e, 'checkbox') || uiName(e, 'toggle')) flip = i;
      if (uiName(e, 'slider')) slider = i;
    }
    uiFocus = field;
    if (flip >= 0) entities[flip].btnToggled = entities[flip].btnToggled ? 0 : 1;
    if (slider >= 0) {
      uiDrag = slider;
      setSliderFromMouse(entities[slider]);
    }
  }

  function roundFill(x, y, w, h, r, style) {
    ctx.fillStyle = style;
    roundRectPath(x, y, w, h, r);
    ctx.fill();
  }

  function widgetFont(e, sh) {
    ctx.font = textFontPx(e, sh, false) + 'px ' + tStyle.face;
    ctx.textAlign = 'left';
    ctx.textBaseline = 'middle';
  }

  function drawCheck(e, sx, sy, sw, sh) {
    const bs = Math.max(8, Math.min(sw, sh));
    const rad = Math.max(2, Math.trunc(bs / 6));
    if (e.btnToggled) {
      roundFill(sx, sy, bs, bs, rad, accentRgb(e));
      ctx.strokeStyle = 'rgb(245,245,245)';
      ctx.lineWidth = 2;
      ctx.beginPath();
      ctx.moveTo(sx + bs / 4, sy + bs / 2);
      ctx.lineTo(sx + bs * 0.42, sy + bs * 0.75);
      ctx.lineTo(sx + bs * 0.75, sy + bs / 4);
      ctx.stroke();
    } else {
      roundFill(sx, sy, bs, bs, rad, trackRgb(e, 'rgb(15,15,15)'));
      ctx.strokeStyle = 'rgb(87,87,87)';
      ctx.lineWidth = 1;
      roundRectPath(sx + 0.5, sy + 0.5, bs - 1, bs - 1, rad);
      ctx.stroke();
    }
    widgetFont(e, sh);
    const tc = uiTextRgb(e, [225, 225, 225]);
    ctx.fillStyle = rgb(tc[0], tc[1], tc[2]);
    fxText(e.text || e.name || 'Checkbox', sx + bs + 8, sy + sh / 2, ctx.fillStyle);
  }

  // On a light track a knob needs an outline to be seen.
  function knobEdge(e, x, y, d) {
    const c = uiStyle(e, 5);
    if (c < 0 || lumOf(unpackRgb(c)) <= 150) return;
    ctx.strokeStyle = 'rgb(150,150,150)';
    ctx.lineWidth = 1;
    roundRectPath(x + 0.5, y + 0.5, d - 1, d - 1, d / 2);
    ctx.stroke();
  }

  function drawToggle(e, sx, sy, sw, sh) {
    let pw = sh * 2;
    if (pw > sw) pw = sw;
    const rad = Math.max(2, sh / 2);
    roundFill(sx, sy, pw, sh, rad, e.btnToggled ? accentRgb(e) : trackRgb(e, 'rgb(70,70,70)'));
    const ks = Math.max(4, sh - 6);
    const kx = e.btnToggled ? sx + pw - ks - 3 : sx + 3;
    roundFill(kx, sy + (sh - ks) / 2, ks, ks, ks / 2, 'rgb(236,236,236)');
    knobEdge(e, kx, sy + (sh - ks) / 2, ks);
    widgetFont(e, sh);
    const tc = uiTextRgb(e, [225, 225, 225]);
    ctx.fillStyle = rgb(tc[0], tc[1], tc[2]);
    fxText(e.text || e.name || 'Toggle', sx + pw + 8, sy + sh / 2, ctx.fillStyle);
  }

  function sliderLayout(e, sx, sy, sw, sh) {
    widgetFont(e, sh);
    const num = String(e.uiValue | 0);
    const numw = ctx.measureText(num).width + 10;
    let labw = 0;
    if (e.text) {
      const lw = ctx.measureText(e.text).width + 8;
      if (lw + numw + 24 <= sw) labw = lw;
    }
    return { num, numw, labw, tx: sx + labw, tw: Math.max(8, sw - labw - numw), ty: sy, th: sh };
  }

  function drawSlider(e, sx, sy, sw, sh) {
    const L = sliderLayout(e, sx, sy, sw, sh);
    widgetFont(e, sh);
    const tc = uiTextRgb(e, [210, 210, 210]);
    ctx.fillStyle = rgb(tc[0], tc[1], tc[2]);
    if (L.labw > 0) fxText(e.text, sx, sy + sh / 2, ctx.fillStyle);
    const trackH = Math.max(4, Math.min(sh, Math.trunc(sh / 3)));
    const ty = sy + (sh - trackH) / 2;
    roundFill(L.tx, ty, L.tw, trackH, trackH / 2, trackRgb(e, 'rgb(15,15,15)'));
    const v = Math.max(0, Math.min(100, e.uiValue | 0));
    const fw = L.tw * v / 100;
    if (fw > 0) roundFill(L.tx, ty, fw, trackH, trackH / 2, accentRgb(e));
    const kr = Math.max(5, Math.min(12, sh / 2));
    const kx = L.tx + L.tw * v / 100 - kr;
    roundFill(kx, sy + sh / 2 - kr, kr * 2, kr * 2, kr, 'rgb(236,236,236)');
    knobEdge(e, kx, sy + sh / 2 - kr, kr * 2);
    ctx.fillStyle = rgb(tc[0], tc[1], tc[2]);
    fxText(L.num, sx + sw - L.numw + 6, sy + sh / 2, ctx.fillStyle);
  }

  function drawBar(e, sx, sy, sw, sh) {
    const rad = uiRadius(e, sw, sh, Math.max(2, Math.min(4, sh / 2)));
    drawGlow(e, sx, sy, sw, sh, rad);
    roundFill(sx, sy, sw, sh, rad, trackRgb(e, 'rgb(15,15,15)'));
    const fw = sw * Math.max(0, Math.min(100, e.uiValue | 0)) / 100;
    if (fw > 0) {
      const gd = uiStyle(e, 6);
      roundFill(sx, sy, fw, sh, rad, gd > 0 ? gradientStyle(sx, sy, fw, sh, accentRgb(e), hexRgb(uiStyle(e, 7)), gd) : accentRgb(e));
    }
  }

  function drawField(e, sx, sy, sw, sh) {
    // typed words show as typed
    const keepRich = richOn;
    richOn = false;
    try { drawFieldBody(e, sx, sy, sw, sh); } finally { richOn = keepRich; }
  }
  function drawFieldBody(e, sx, sy, sw, sh) {
    uiBlink++;
    const rad = uiRadius(e, sw, sh, Math.min(Math.max(2, Math.trunc(4 * uiScaleY)), sh / 2));
    roundFill(sx, sy, sw, sh, rad, trackRgb(e, 'rgb(15,15,15)'));
    const bcol = uiStyle(e, 4);
    ctx.strokeStyle = (uiFocus >= 0 && entities[uiFocus] === e) ? accentRgb(e) : (bcol >= 0 ? hexRgb(bcol) : 'rgb(70,70,70)');
    ctx.lineWidth = 1;
    roundRectPath(sx + 0.5, sy + 0.5, sw - 1, sh - 1, rad);
    ctx.stroke();
    widgetFont(e, sh);
    const focused = uiFocus >= 0 && entities[uiFocus] === e;
    const txt = e.text || '';
    const tc = uiTextRgb(e, [225, 225, 225]);
    fxText(txt || (focused ? '' : 'Text'), sx + 8, sy + sh / 2, txt || focused ? rgb(tc[0], tc[1], tc[2]) : 'rgb(128,128,128)');
    if (focused && Math.floor(uiBlink / 18) % 2 === 0) {
      const cx = sx + 8 + ctx.measureText(txt).width + 1;
      ctx.fillStyle = 'rgb(225,225,225)';
      ctx.fillRect(cx, sy + 4, 2, sh - 8);
    }
  }

  function drawUiBox(e, sx, sy, sw, sh) {
    if (uiName(e, 'checkbox')) { drawCheck(e, sx, sy, sw, sh); return; }
    if (uiName(e, 'toggle')) { drawToggle(e, sx, sy, sw, sh); return; }
    if (uiName(e, 'slider')) { drawSlider(e, sx, sy, sw, sh); return; }
    if (uiName(e, 'bar')) { drawBar(e, sx, sy, sw, sh); return; }
    if (uiName(e, 'field')) { drawField(e, sx, sy, sw, sh); return; }
    if (uiName(e, 'dropdown')) { drawDropdown(e, sx, sy, sw, sh); return; }
    if (uiName(e, 'tabs')) { drawTabs(e, sx, sy, sw, sh); return; }
    if (uiName(e, 'slot')) { drawSlot(e, sx, sy, sw, sh); return; }
    if (uiName(e, 'radial')) return;   // shows only while open, over everything
    if (entIsButton(e)) {
      // a picture for the state swaps in for the normal one
      const st = buttonState(e, sx, sy, sw, sh);
      const p = st === 1 ? e.uiImgHover : st === 2 ? (e.uiImgPress || e.uiImgHover) : st === 3 ? e.uiImgOff : '';
      const img = p ? images.get(relImg(p)) : null;
      if (img) {
        const keep = [e.sprite, e.img];
        e.sprite = relImg(p); e.img = img;
        drawUiBoxBody(e, sx, sy, sw, sh);
        e.sprite = keep[0]; e.img = keep[1];
        return;
      }
    }
    drawUiBoxBody(e, sx, sy, sw, sh);
  }

  function drawUiBoxBody(e, sx, sy, sw, sh) {
    const button = entIsButton(e);
    let autoRad = Math.trunc(4 * uiScaleY);
    if (autoRad < 2 && !(uiStyle(e, 2) >= 0)) autoRad = 2;
    const rad = uiRadius(e, sw, sh, autoRad);
    let drop = Math.trunc(2 * uiScaleY);
    if (drop < 1) drop = 1;
    const fill = buttonFill(e, sx, sy, sw, sh);
    drawGlow(e, sx, sy, sw, sh, rad);
    if (e.uiNine && e.sprite && drawNine(e, sx, sy, sw, sh)) return;
    // An image button (state pictures or an icon): the picture is the face.
    if (button && e.sprite && (e.uiImgHover || e.uiImgPress || e.uiImgOff || e.uiIcon)) {
      ctx.save();
      ctx.beginPath();
      ctx.rect(sx, sy, sw, sh);
      ctx.clip();
      drawAnimSprite(e, sx, sy, sw, sh);
      ctx.restore();
      return;
    }
    const shadow = e.uiShadow | 0;
    if (shadow === 2 || (shadow === 0 && !button)) {
      // soft elevation: a blurred dark halo, a little below the box
      const es = Math.max(2, Math.trunc((button ? 4 : 10) * uiScaleY));
      ctx.save();
      ctx.globalAlpha = uiAlphaMul * (Math.max(0, Math.min(1, (e.a == null ? 255 : e.a) / 255)));
      ctx.shadowColor = 'rgba(0,0,0,0.45)';
      ctx.shadowBlur = es * 1.6;
      ctx.shadowOffsetY = Math.trunc(es / 3 + drop / 2);
      ctx.fillStyle = rgb(fill[0], fill[1], fill[2]);
      roundRectPath(sx, sy, sw, sh, rad);
      ctx.fill();
      ctx.restore();
    }
    const gdir = uiStyle(e, 6);
    if (gdir > 0) {
      // the end color follows hover / press by the same amount
      const base = baseRgb(e), c2 = unpackRgb(uiStyle(e, 7));
      const d = [fill[0] - base[0], fill[1] - base[1], fill[2] - base[2]];
      ctx.fillStyle = gradientStyle(sx, sy, sw, sh, rgb(fill[0], fill[1], fill[2]),
        rgb(clampCh(c2[0] + d[0]), clampCh(c2[1] + d[1]), clampCh(c2[2] + d[2])), gdir);
    } else {
      ctx.fillStyle = rgb(fill[0], fill[1], fill[2]);
    }
    roundRectPath(sx, sy, sw, sh, rad);
    ctx.fill();
    const border = uiStyle(e, 3);
    let drawEdge = false;
    let thick = 1;
    if (border < 0) drawEdge = !button;
    else if (border > 0) {
      drawEdge = true;
      thick = Math.max(1, border * uiScaleY);
    }
    if (drawEdge) {
      const lift = (v) => Math.min(255, v + 22);
      const bc = uiStyle(e, 4);
      ctx.strokeStyle = bc >= 0 ? hexRgb(bc) : rgb(lift(fill[0]), lift(fill[1]), lift(fill[2]));
      ctx.lineWidth = thick;
      roundRectPath(sx + 0.5, sy + 0.5, sw - 1, sh - 1, rad);
      ctx.stroke();
    }
    if ((e.sprite && e.sprite.length) || String(e.animFrames || '').trim()) {
      ctx.save();
      ctx.beginPath();
      ctx.rect(sx, sy, sw, sh);
      ctx.clip();
      drawAnimSprite(e, sx, sy, sw, sh);
      ctx.restore();
    }
  }

  function motionAt(e, ms) {
    const raw = String((e && e.animMotion) || '').trim();
    if (!raw) return null;
    const keys = raw.split(';').filter(Boolean).map((part) => part.split(',').map((n) => parseInt(n, 10) || 0));
    if (!keys.length) return null;
    const span = keys[keys.length - 1][0] || 0;
    let t = ms < 0 ? 0 : ms;
    if (e.animLoop && span > 0) t %= span;
    else if (span > 0 && t > span) t = span;
    const ease = (kind, f) => {
      if (f <= 0) return 0;
      if (f >= 1) return 1;
      if (kind === 1) return f * f * (3 - 2 * f);
      if (kind === 2) { const r = 1 - f; return 1 - r * r * r; }
      if (kind === 3) return f * f * f;
      if (kind === 4) return 0;
      if (kind === 5) { const c1 = 1.70158, c3 = c1 + 1, r = f - 1; return 1 + c3 * r * r * r + c1 * r * r; }
      return f;
    };
    const lerp = (a, b, f) => a + Math.round((b - a) * f);
    let prev = keys[0];
    if (t <= prev[0]) return { dx: prev[1] || 0, dy: prev[2] || 0, dw: prev[3] || 0, dh: prev[4] || 0, drot: prev[5] || 0, da: prev[6] || 0 };
    for (let i = 1; i < keys.length; i++) {
      const b = keys[i];
      if (t <= b[0]) {
        const den = b[0] - prev[0];
        if (den < 1) return { dx: b[1] || 0, dy: b[2] || 0, dw: b[3] || 0, dh: b[4] || 0, drot: b[5] || 0, da: b[6] || 0 };
        const f = ease(b[7] || 0, (t - prev[0]) / den);
        return {
          dx: lerp(prev[1] || 0, b[1] || 0, f),
          dy: lerp(prev[2] || 0, b[2] || 0, f),
          dw: lerp(prev[3] || 0, b[3] || 0, f),
          dh: lerp(prev[4] || 0, b[4] || 0, f),
          drot: lerp(prev[5] || 0, b[5] || 0, f),
          da: lerp(prev[6] || 0, b[6] || 0, f)
        };
      }
      prev = b;
    }
    const last = keys[keys.length - 1];
    return { dx: last[1] || 0, dy: last[2] || 0, dw: last[3] || 0, dh: last[4] || 0, drot: last[5] || 0, da: last[6] || 0 };
  }

  function hoverOver(e, sx, sy, sw, sh) {
    return mouseX >= sx && mouseY >= sy && mouseX < sx + sw && mouseY < sy + sh;
  }

  function reactTick() {
    const dt = dtSeconds;
    for (const e of entities) {
      if (!e || !e.active) continue;
      const parts = String(e.animHover || '').split(',');
      const turn = parseInt(parts[0], 10) || 0;
      let ms = parseInt(parts[1], 10) || 180;
      if (!turn) { e.react = 0; continue; }
      if (ms < 40) ms = 180;
      let over;
      if (entIsUi(e)) over = uiMouseIn(e) || (navShown && navFocus === e.slot);
      else over = hoverOver(e, worldToScreenX(e.x), worldToScreenY(e.y), worldLen(e.w), worldLen(e.h));
      const goal = over ? turn : 0;
      const step = Math.min(1, Math.max(0, dt * 1000 / ms));
      e.react = (e.react || 0) + (goal - (e.react || 0)) * step;
    }
  }

  function drawEntity(e, sx, sy, sw, sh) {
    const mot = motionAt(e, (e.animTime || 0) * 1000);
    const saveRot = e.rot;
    const saveA = e.a;
    if (mot) {
      sx += mot.dx; sy += mot.dy; sw += mot.dw; sh += mot.dh;
      if (sw < 1) sw = 1;
      if (sh < 1) sh = 1;
      e.rot = ((e.rot | 0) + mot.drot);
      e.a = Math.max(0, Math.min(255, (e.a | 0) + mot.da));
    }
    e.rot = (e.rot | 0) + (e.react || 0);
    const ui = entIsUi(e);
    if (ui) textStyleBegin(e);
    const drawn = drawEntityBody(e, sx, sy, sw, sh);
    if (ui) textStyleEnd();
    e.rot = saveRot;
    e.a = saveA;
    return drawn;
  }

  function drawEntityBody(e, sx, sy, sw, sh) {
    if (e.rot && entIsUi(e) && e.kind !== 'sprite2d') {
      ctx.save();
      ctx.translate(sx + sw / 2, sy + sh / 2);
      ctx.rotate(e.rot * Math.PI / 180);
      const saved = e.rot;
      e.rot = 0;
      drawEntityBody(e, -sw / 2, -sh / 2, sw, sh);
      e.rot = saved;
      ctx.restore();
      return;
    }
    if (e.kind === 'label') {
      const txt = e.text || e.name;
      const lc = baseRgb(e);
      fillTextBox(txt, sx, sy, sw, sh, textFontPx(e, sh, true), rgb(lc[0], lc[1], lc[2]),
        uiLenW(e.fontOx || 0), uiLenH(e.fontOy || 0), uiHa(e), uiVa(e), false, true);
      return;
    }
    if (!(entIsUi(e) && e.kind !== 'sprite2d') && drawAnimSprite(e, sx, sy, sw, sh)) return;
    ctx.fillStyle = rgb(e.r, e.g, e.b);
    if (e.rot) {
      ctx.save();
      const cx = sx + sw / 2, cy = sy + sh / 2;
      ctx.translate(cx, cy);
      ctx.rotate(e.rot * Math.PI / 180);
      ctx.fillRect(-sw / 2, -sh / 2, sw, sh);
      ctx.restore();
    } else if (entIsUi(e)) {
      drawUiBox(e, sx, sy, sw, sh);
    } else {
      ctx.fillRect(sx, sy, sw, sh);
    }
    // disabled with its own picture: the picture stays, the words fade
    const dimCap = !!(e.uiDisabled && e.uiImgOff);
    if (dimCap) { ctx.save(); ctx.globalAlpha *= 0.43; }
    if (e.uiIcon && entIsButton(e) && sw > 10 && sh > 8 && !e.rot) {
      let ha = uiHa(e);
      if (ha === 0 && uiVa(e) === 0 && !e.fontOx && !e.fontOy) ha = 1;
      drawIconCaption(e, sx, sy, sw, sh, e.text || '', ha);
    } else if (e.text && sw > 10 && sh > 8 && !e.rot && !ownsCaption(e)) {
      const tc = uiTextRgb(e, [230, 230, 230]);
      let ha = uiHa(e), va = uiVa(e);
      // like the desktop runtime: a button left at the default alignment centers its caption
      if (entIsButton(e) && ha === 0 && va === 0 && !e.fontOx && !e.fontOy) { ha = 1; va = 1; }
      fillTextBox(e.text, sx, sy, sw, sh, textFontPx(e, sh, false), rgb(tc[0], tc[1], tc[2]),
        uiLenW(e.fontOx || 0), uiLenH(e.fontOy || 0), ha, va, true);
    }
    if (dimCap) ctx.restore();
  }

  function entShown(e) {
    let guard = 0;
    let cur = e;
    while (cur && guard < 64) {
      if (cur.visible === false) return false;
      if (cur.parentSlot < 0) return true;
      cur = entities[cur.parentSlot];
      guard++;
    }
    return true;
  }

  const PART_MAX = 640;
  const webParts = [];
  const burstImgs = new Map();
  let partRng = 1;
  let tintCanvas = null;
  let tintCtx = null;

  function partRnd() {
    partRng = (Math.imul(partRng, 1664525) + 1013904223) >>> 0;
    return (partRng >>> 8) / 16777216;
  }

  function burstImage(path) {
    if (!path) return null;
    let img = burstImgs.get(path);
    if (!img) {
      img = new Image();
      img.src = path;
      burstImgs.set(path, img);
    }
    return img;
  }

  function partSpawn(img, x, y, size, speed, spreadDeg, life, r, g, b, a) {
    if (!img || webParts.length >= PART_MAX) return 0;
    const spread = Math.max(0, spreadDeg) * 0.0174532925;
    const el = partRnd() * spread;
    const az = partRnd() * 6.2831853;
    webParts.push({
      img, x, y,
      vx: Math.sin(el) * Math.cos(az) * speed,
      vy: -Math.cos(el) * speed,
      life, maxLife: life > 0.05 ? life : 0.05,
      size, r, g, b, a
    });
    return 1;
  }

  function partTick() {
    let dt = dtSeconds;
    if (dt < 0.001) dt = 0.016;
    if (dt > 0.05) dt = 0.05;
    for (const e of entities) {
      if (!e || !e.active || e.kind !== 'emitter' || !entShown(e) || !e.sprite) continue;
      if (!e.img) {
        e.img = new Image();
        e.img.src = e.sprite;
      }
      e.emitAcc += dt * (e.emitRate | 0);
      let guard = 8;
      let have = 0;
      for (const p of webParts) if (p.tag === e.slot) have++;
      while (e.emitAcc >= 1 && guard > 0) {
        if (have >= 40) { e.emitAcc = 0; break; }
        e.emitAcc -= 1;
        guard--;
        if (partSpawn(e.img, e.x + e.w * 0.5, e.y + e.h * 0.5, e.emitSize, e.emitSpeed, e.emitSpread, e.emitLife / 1000, e.r, e.g, e.b, e.a)) {
          webParts[webParts.length - 1].tag = e.slot;
          have++;
        }
      }
    }
    for (let i = webParts.length - 1; i >= 0; i--) {
      const p = webParts[i];
      p.life -= dt;
      if (p.life <= 0) { webParts.splice(i, 1); continue; }
      p.vy += 420 * dt;
      p.x += p.vx * dt;
      p.y += p.vy * dt;
    }
  }

  function partBlit(img, sx, sy, sw, sh, r, g, b, a) {
    if (!img || !img.complete || img.naturalWidth < 1 || a < 1 || sw < 1) return;
    ctx.save();
    ctx.globalAlpha = uiAlphaMul * (a / 255);
    if (r > 250 && g > 250 && b > 250) {
      ctx.drawImage(img, sx, sy, sw, sh);
      ctx.restore();
      return;
    }
    if (!tintCanvas) {
      tintCanvas = document.createElement('canvas');
      tintCtx = tintCanvas.getContext('2d');
    }
    if (tintCanvas.width < sw || tintCanvas.height < sh) {
      tintCanvas.width = Math.max(tintCanvas.width, sw);
      tintCanvas.height = Math.max(tintCanvas.height, sh);
    }
    tintCtx.clearRect(0, 0, sw, sh);
    tintCtx.globalCompositeOperation = 'source-over';
    tintCtx.drawImage(img, 0, 0, sw, sh);
    tintCtx.globalCompositeOperation = 'multiply';
    tintCtx.fillStyle = 'rgb(' + r + ',' + g + ',' + b + ')';
    tintCtx.fillRect(0, 0, sw, sh);
    tintCtx.globalCompositeOperation = 'destination-in';
    tintCtx.drawImage(img, 0, 0, sw, sh);
    ctx.drawImage(tintCanvas, 0, 0, sw, sh, sx, sy, sw, sh);
    ctx.restore();
  }

  function partDraw() {
    for (const p of webParts) {
      const fade = p.life / p.maxLife;
      const a = p.a * (fade < 0 ? 0 : fade);
      const sw = Math.max(1, p.size * camZoom);
      partBlit(p.img, worldToScreenX(p.x) - sw * 0.5, worldToScreenY(p.y) - sw * 0.5, sw, sw, p.r, p.g, p.b, a);
    }
  }

  function entitiesByDepth() {
    const list = [];
    for (const e of entities) if (e && e.active) list.push(e);
    list.sort((a, b) => (a.z - b.z) || (a.slot - b.slot));
    return list;
  }

  function drawWorld() {
    for (const e of entitiesByDepth()) {
      if (!e || !e.active || !entShown(e) || entIsEmpty(e) || entIsUi(e) || entIsCamera(e) || e.kind === 'emitter') continue;
      drawEntity(e,
        worldToScreenX(e.x), worldToScreenY(e.y),
        worldLen(e.w), worldLen(e.h));
    }
  }

  function drawUi() {
    uiLayoutGameView();
    for (const e of entitiesByDepth()) {
      if (!e || !e.active || !entShown(e) || !entIsUi(e)) continue;
      const q = uiScreenRect(e);
      const c = uiScreenClip(e);
      if (c) {
        if (c.w <= 0 || c.h <= 0 || q.x >= c.x + c.w || q.y >= c.y + c.h || q.x + q.w <= c.x || q.y + q.h <= c.y) continue;
        ctx.save();
        ctx.beginPath();
        ctx.rect(c.x, c.y, c.w, c.h);
        ctx.clip();
      }
      let op = e.ur && e.ur.op !== undefined ? e.ur.op : 1;
      const sc = e.ur && e.ur.sc !== undefined ? e.ur.sc : 1;
      if (e.uiDisabled && !e.uiImgOff) op *= 0.45;
      if (e.uiDialog && op >= 0.004) {
        // a dialog dims what is behind it
        const gv = gameViewRect();
        ctx.save();
        ctx.fillStyle = 'rgba(0,0,0,' + (op * 150 / 255) + ')';
        ctx.fillRect(gv.x, gv.y, gv.w, gv.h);
        ctx.restore();
      }
      if (op >= 0.004) {
        const savedScale = uiScaleY;
        if (Math.abs(sc - 1) > 0.001) uiScaleY = uiScaleY * sc;
        ctx.save();
        uiAlphaMul = op;
        ctx.globalAlpha = op;
        drawEntity(e, q.x, q.y, q.w, q.h);
        if (e.uiScroll) drawScrollbar(e, q);
        if (navShown && navFocus === e.slot) drawFocusRing(e, q);
        ctx.restore();
        uiAlphaMul = 1;
        uiScaleY = savedScale;
      }
      if (c) ctx.restore();
    }
    overlaysDraw();
  }

  // A thin bar along a scroll panel's right (or bottom) edge.
  function drawScrollbar(e, q) {
    const [mx, my] = uiScrollLimits(e);
    const across = e.uiLayout === 1 || (my <= 0 && mx > 0);
    const max = across ? mx : my;
    if (max <= 0) return;
    const len = across ? q.w : q.h;
    const view = across ? e.ur.w : e.ur.h;
    const t = Math.max(4, 3 * uiScaleY);
    const knob = Math.max(t * 4, len * view / (view + max));
    const pos = (len - knob) * ((across ? e.scrollX : e.scrollY) / max);
    const c = uiScreenClip(e);
    if (c) { ctx.save(); ctx.beginPath(); ctx.rect(c.x, c.y, c.w, c.h); ctx.clip(); }
    ctx.fillStyle = 'rgba(255,255,255,0.10)';
    if (across) ctx.fillRect(q.x + 2, q.y + q.h - t - 2, q.w - 4, t);
    else ctx.fillRect(q.x + q.w - t - 2, q.y + 2, t, q.h - 4);
    ctx.fillStyle = 'rgba(255,255,255,0.45)';
    if (across) ctx.fillRect(q.x + 2 + pos * (q.w - 4) / len, q.y + q.h - t - 2, knob * (q.w - 4) / len, t);
    else ctx.fillRect(q.x + q.w - t - 2, q.y + 2 + pos * (q.h - 4) / len, t, knob * (q.h - 4) / len);
    if (c) ctx.restore();
  }

  function drawScene() {
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.fillStyle = 'rgb(28,32,40)';
    ctx.fillRect(0, 0, canvas.width, canvas.height);
    const gv = gameViewRect();
    if (gv.x > 0 || gv.y > 0 || gv.w !== viewW || gv.h !== viewH) {
      ctx.fillStyle = 'rgb(14,16,22)';
      if (gv.y > 0) ctx.fillRect(0, 0, viewW, gv.y);
      if (gv.y + gv.h < viewH) ctx.fillRect(0, gv.y + gv.h, viewW, viewH - (gv.y + gv.h));
      if (gv.x > 0) ctx.fillRect(0, gv.y, gv.x, gv.h);
      if (gv.x + gv.w < viewW) ctx.fillRect(gv.x + gv.w, gv.y, viewW - (gv.x + gv.w), gv.h);
    }
    snapToMainCamera();
    partTick();
    drawWorld();
    partDraw();
    drawUi();
  }

  function aabbOverlap(a, b) {
    return a.x < b.x + b.w && a.x + a.w > b.x &&
           a.y < b.y + b.h && a.y + a.h > b.y;
  }

  function entFirstOverlap(slot, prefix) {
    const me = entities[slot];
    if (!me || !me.active) return -1;
    for (let i = 0; i < entities.length; i++) {
      const o = entities[i];
      if (!o || !o.active || i === slot) continue;
      if (prefix && o.name.substring(0, prefix.length) !== prefix) continue;
      if (aabbOverlap(me, o)) return i;
    }
    return -1;
  }

  /* Mirror native engine_entity_set_x/y: moving a parent shifts its whole
     subtree by the same delta, so a camera parented under the player follows. */
  function propagateDelta(slot, dx, dy) {
    if (dx === 0 && dy === 0) return;
    for (let s = 0; s < entities.length; s++) {
      const e = entities[s];
      if (!e || !e.active || e.parentSlot !== slot) continue;
      e.x += dx;
      e.y += dy;
      propagateDelta(s, dx, dy);
    }
  }


  // ---------------------------------------------------------------------------
  // Behavior (same rules as host/ui_behave.inl): show / hide animations,
  // tweens, screens with a back stack, keyboard / gamepad focus.
  // ---------------------------------------------------------------------------
  let tweens = [];
  let screenStack = [];          // entity ids; the last one is on top
  const screenFocus = new Map(); // screen id -> id focused when it was left
  let navFocus = -1, navShown = false, escUsed = false;
  let navMouseX = -1e9, navMouseY = -1e9;
  const padPrev = [0, 0, 0, 0];
  let padNow = [0, 0, 0, 0];
  let padNavHeld = -1, padNavWait = 0;

  function ease(k, t) {
    t = Math.max(0, Math.min(1, t));
    switch (k) {
      case 0: return t;
      case 2: return t < 0.5 ? 4 * t * t * t : 1 - Math.pow(-2 * t + 2, 3) / 2;
      case 3: { const c1 = 1.70158, c3 = c1 + 1, u = t - 1; return 1 + c3 * u * u * u + c1 * u * u; }
      case 4: {
        const n = 7.5625, d = 2.75;
        if (t < 1 / d) return n * t * t;
        if (t < 2 / d) { t -= 1.5 / d; return n * t * t + 0.75; }
        if (t < 2.5 / d) { t -= 2.25 / d; return n * t * t + 0.9375; }
        t -= 2.625 / d; return n * t * t + 0.984375;
      }
      case 5: return t * t * t;
      default: { const u = 1 - t; return 1 - u * u * u; }
    }
  }
  function easeByName(n) {
    n = String(n || '').toLowerCase();
    if (n === 'linear' || n === 'even') return 0;
    if (n === 'ease_in_out' || n === 'in_out' || n === 'smooth_both') return 2;
    if (n === 'overshoot' || n === 'back' || n === 'pop') return 3;
    if (n === 'bounce') return 4;
    if (n === 'ease_in' || n === 'in' || n === 'speed_up') return 5;
    return 1;
  }
  function mo(e) {
    if (!e.mo) e.mo = { box: 0, boy: 0, bsc: 1, bop: 1, aox: 0, aoy: 0, asc: 1, aop: 1, anim: 0, t: 0 };
    return e.mo;
  }
  const fxIn = (e) => e.uiInFx;
  const fxOut = (e) => e.uiOutFx < 0 ? e.uiInFx : e.uiOutFx;
  function animPose(m, fx, dist, k) {
    m.aox = 0; m.aoy = 0; m.asc = 1; m.aop = 1;
    if (fx >= 1 && fx <= 7) m.aop = 1 - k;
    if (fx === 2) m.aox = -dist * k;
    if (fx === 3) m.aox = dist * k;
    if (fx === 4) m.aoy = -dist * k;
    if (fx === 5) m.aoy = dist * k;
    if (fx === 6) m.asc = 1 - 0.2 * k;
    if (fx === 7) m.asc = 1 + 0.2 * k;
    m.aop = Math.max(0, Math.min(1, m.aop));
    if (m.asc < 0) m.asc = 0;
  }
  function animRest(m) { m.anim = 0; m.t = 0; m.aox = 0; m.aoy = 0; m.asc = 1; m.aop = 1; }
  function leaving(e) {
    let cur = e, guard = 0;
    while (cur && guard++ < 64) {
      if (cur.mo && cur.mo.anim === 2) return true;
      cur = cur.parentSlot >= 0 ? entities[cur.parentSlot] : null;
    }
    return false;
  }
  function entering(e) {
    let cur = e, guard = 0;
    while (cur && guard++ < 64) {
      if (cur.mo && cur.mo.anim === 1) return true;
      cur = cur.parentSlot >= 0 ? entities[cur.parentSlot] : null;
    }
    return false;
  }
  function showEnt(e, on) {
    if (!e || !e.active) return;
    const m = mo(e);
    if (on) {
      if (m.anim === 2) {
        if (fxIn(e) > 0 && e.uiInMs > 0) { m.anim = 1; m.t = Math.max(0, Math.min(1, 1 - m.t)); }
        else animRest(m);
        e.visible = true;
        return;
      }
      if (e.visible !== false) return;
      e.visible = true;
      if (fxIn(e) > 0 && e.uiInMs > 0) { m.anim = 1; m.t = 0; animPose(m, fxIn(e), e.uiAnimDist, 1); }
    } else {
      if (e.visible === false || m.anim === 2) return;
      if (fxOut(e) > 0 && e.uiOutMs > 0) {
        const start = m.anim === 1 ? Math.max(0, Math.min(1, 1 - m.t)) : 0;
        m.anim = 2; m.t = start;
        return;
      }
      animRest(m);
      e.visible = false;
    }
  }
  function entByName(name, within) {
    if (!name) return null;
    let found = null;
    for (const e of entities) {
      if (!e || !e.active || e.name !== name) continue;
      if (within && !isUnder(e, within)) { if (!found) found = e; continue; }
      return e;
    }
    return found;
  }
  function entById(id) {
    const s = idToSlot.get(id);
    return s !== undefined && entities[s] && entities[s].active ? entities[s] : null;
  }
  function isUnder(e, top) {
    let cur = e, guard = 0;
    while (cur && guard++ < 64) {
      if (cur === top) return true;
      cur = cur.parentSlot >= 0 ? entities[cur.parentSlot] : null;
    }
    return false;
  }
  function screensPrune() { screenStack = screenStack.filter((id) => entById(id)); }
  function openScreen(e) {
    if (!e) return false;
    for (const o of entities) {
      if (!o || !o.active || o === e || !o.uiScreen || o.visible === false) continue;
      if (isUnder(e, o) || isUnder(o, e)) continue;
      showEnt(o, false);
    }
    showEnt(e, true);
    screensPrune();
    if (screenStack.length && navFocus >= 0 && entities[navFocus]) screenFocus.set(screenStack[screenStack.length - 1], entities[navFocus].id);
    screenStack = screenStack.filter((id) => id !== e.id);
    screenStack.push(e.id);
    navFocus = -1;
    return true;
  }
  function screenBack() {
    screensPrune();
    if (screenStack.length < 2) return false;
    const top = entById(screenStack.pop());
    const prev = entById(screenStack[screenStack.length - 1]);
    if (top) showEnt(top, false);
    if (prev) showEnt(prev, true);
    navFocus = -1;
    const f = entById(screenFocus.get(screenStack[screenStack.length - 1]));
    if (f) navFocus = f.slot;
    return true;
  }
  function screenTop() {
    screensPrune();
    for (let i = screenStack.length - 1; i >= 0; i--) {
      const e = entById(screenStack[i]);
      if (e && e.visible !== false && !leaving(e)) return e;
    }
    return null;
  }

  function tweenGet(e, prop) {
    const m = mo(e);
    switch (prop) {
      case 'x': return e.x; case 'y': return e.y; case 'w': case 'width': return e.w; case 'h': case 'height': return e.h;
      case 'rot': case 'rotation': return e.rot | 0; case 'alpha': return e.a;
      case 'value': return e.uiValue; case 'offset_x': return m.box; case 'offset_y': return m.boy;
      case 'scale': return m.bsc; case 'opacity': case 'fade': return m.bop;
      case 'text_size': case 'size': return e.fontPx;
      default: return 0;
    }
  }
  function tweenSet(e, prop, v, c0, c1, k) {
    const m = mo(e);
    switch (prop) {
      case 'x': api.ent_set_x(e.slot, Math.round(v)); break;
      case 'y': api.ent_set_y(e.slot, Math.round(v)); break;
      case 'w': case 'width': e.w = Math.max(0, Math.round(v)); break;
      case 'h': case 'height': e.h = Math.max(0, Math.round(v)); break;
      case 'rot': case 'rotation': e.rot = Math.round(v); break;
      case 'alpha': e.a = Math.max(0, Math.min(255, Math.round(v))); break;
      case 'color': {
        const ch = (sh) => Math.round(((c0 >> sh) & 255) + (((c1 >> sh) & 255) - ((c0 >> sh) & 255)) * k);
        e.r = ch(16); e.g = ch(8); e.b = ch(0); e.uiOwnFill = 1; break;
      }
      case 'value': e.uiValue = Math.max(0, Math.min(100, Math.round(v))); break;
      case 'offset_x': m.box = v; break;
      case 'offset_y': m.boy = v; break;
      case 'scale': m.bsc = Math.max(0, v); break;
      case 'opacity': case 'fade': m.bop = Math.max(0, Math.min(1, v)); break;
      case 'text_size': case 'size': e.fontPx = Math.max(1, Math.round(v)); break;
    }
  }
  function tweenStart(e, prop, to, secs, easeName) {
    if (!e) return;
    tweens = tweens.filter((t) => !(t.e === e && t.prop === prop));
    const t = { e, prop, from: tweenGet(e, prop), to: +to, t: 0, dur: +secs, ease: easeByName(easeName),
                c0: (e.r << 16) | (e.g << 8) | e.b, c1: (+to) | 0 };
    if (!(t.dur > 0)) { tweenSet(e, prop, t.to, t.c0, t.c1, 1); return; }
    tweens.push(t);
  }

  function behaveTick(dt) {
    for (let i = tweens.length - 1; i >= 0; i--) {
      const t = tweens[i];
      if (!t.e.active) { tweens.splice(i, 1); continue; }
      t.t += dt / Math.max(0.001, t.dur);
      const p = Math.min(1, t.t), k = ease(t.ease, p);
      tweenSet(t.e, t.prop, t.from + (t.to - t.from) * k, t.c0, t.c1, k);
      if (p >= 1) tweens.splice(i, 1);
    }
    for (const e of entities) {
      if (!e || !e.mo || !e.mo.anim) continue;
      const m = e.mo, inn = m.anim === 1;
      m.t += dt * 1000 / Math.max(1, inn ? e.uiInMs : e.uiOutMs);
      const p = Math.min(1, m.t);
      const k = inn ? 1 - ease(e.uiInEase, p) : ease(e.uiOutEase, p);
      animPose(m, inn ? fxIn(e) : fxOut(e), e.uiAnimDist, k);
      if (p >= 1) { animRest(m); if (!inn) e.visible = false; }
    }
  }

  function uiMotionApply() {
    let any = false;
    for (const e of entities) {
      const m = e && e.mo;
      if (m && (m.anim || m.box || m.boy || m.bsc !== 1 || m.bop !== 1 || m.aox || m.aoy || m.asc !== 1 || m.aop !== 1)) { any = true; break; }
    }
    if (!any) return;
    const maps = new Map();
    const solve = (e) => {
      if (maps.has(e.slot)) return maps.get(e.slot);
      maps.set(e.slot, { a: 1, bx: 0, by: 0, op: 1 });   // a loop in the parents stops here
      let P = { a: 1, bx: 0, by: 0, op: 1 };
      const p = e.parentSlot;
      if (p >= 0 && p !== e.slot && uiSlotOk(p)) P = solve(entities[p]);
      const m = e.mo;
      const sc = m ? m.bsc * m.asc : 1, ox = m ? m.box + m.aox : 0, oy = m ? m.boy + m.aoy : 0, op = m ? m.bop * m.aop : 1;
      const r = e.ur;
      const cx = r.x + r.w / 2, cy = r.y + r.h / 2;
      const M = { a: P.a * sc, bx: P.a * (cx * (1 - sc) + ox) + P.bx, by: P.a * (cy * (1 - sc) + oy) + P.by, op: P.op * op };
      maps.set(e.slot, M);
      return M;
    };
    for (const e of entities) if (e && uiSlotOk(e.slot) && e.ur) solve(e);
    for (const e of entities) {
      if (!e || !uiSlotOk(e.slot) || !e.ur) continue;
      const M = maps.get(e.slot), r = e.ur;
      r.x = M.a * r.x + M.bx; r.y = M.a * r.y + M.by; r.w *= M.a; r.h *= M.a;
      r.sc = M.a; r.op = M.op;
      if (r.clipped) {
        const Q = (e.parentSlot >= 0 && maps.get(e.parentSlot)) || M;
        r.cx = Q.a * r.cx + Q.bx; r.cy = Q.a * r.cy + Q.by; r.cw *= Q.a; r.ch *= Q.a;
      }
    }
  }

  function behaveBegin() {
    tweens = []; screenStack = []; screenFocus.clear(); navFocus = -1; navShown = false;
    dialogOrder = []; dialogFocusFrom = 0; dialogSeen = 0; ddOpen = -1; qd = null; qdAnswer = null; tipSlot = -1;
    const open = entities.filter((e) => e && e.active && e.uiScreen && entIsUi(e) && entShown(e));
    open.sort((a, b) => (a.z | 0) - (b.z | 0));
    for (const e of open) screenStack.push(e.id);
    for (const e of entities) {
      if (!e || !e.active || !entIsUi(e) || e.visible === false) continue;
      if (fxIn(e) <= 0 || e.uiInMs <= 0) continue;
      const m = mo(e);
      m.anim = 1; m.t = 0;
      animPose(m, fxIn(e), e.uiAnimDist, 1);
    }
  }

  // ---- focus ----
  function focusKind(e) {
    return uiName(e, 'button') || uiName(e, 'checkbox') || uiName(e, 'toggle') || uiName(e, 'slider') || uiName(e, 'field')
        || uiName(e, 'dropdown') || uiName(e, 'tabs');
  }
  function focusable(e, scope) {
    if (!e || !e.active || !entIsUi(e) || !focusKind(e) || !entShown(e) || leaving(e) || !e.ur || e.uiDisabled) return false;
    if (scope && !isUnder(e, scope)) return false;
    const r = e.ur;
    if (r.w < 1 || r.h < 1) return false;
    if (r.op !== undefined && r.op < 0.05 && !entering(e)) return false;
    if (r.clipped) {
      const x0 = Math.max(r.x, r.cx), x1 = Math.min(r.x + r.w, r.cx + r.cw);
      const y0 = Math.max(r.y, r.cy), y1 = Math.min(r.y + r.h, r.cy + r.ch);
      if (x1 - x0 < 2 || y1 - y0 < 2) return false;
    }
    return true;
  }
  const readKey = (r) => Math.floor((r.y + r.h / 2) / 24) * 100000 + (r.x + r.w / 2);
  function navFirst(scope) {
    if (scope) {
      const f = entByName(scope.uiFirstFocus, scope);
      if (f && focusable(f, scope)) return f.slot;
    }
    let best = -1, bk = 0;
    for (const e of entities) {
      if (!focusable(e, scope)) continue;
      const k = readKey(e.ur);
      if (best < 0 || k < bk) { best = e.slot; bk = k; }
    }
    return best;
  }
  function navPick(fromSlot, dir, scope) {
    const from = entities[fromSlot];
    if (!focusable(from, scope)) return navFirst(scope);
    const over = from.uiNav[dir];
    if (over) {
      const t = entByName(over, scope);
      if (t && focusable(t, scope)) return t.slot;
    }
    const a = from.ur, ax = a.x + a.w / 2, ay = a.y + a.h / 2;
    let best = -1, bs = 0;
    for (const e of entities) {
      if (!e || e === from || !focusable(e, scope)) continue;
      const b = e.ur, bx = b.x + b.w / 2, by = b.y + b.h / 2;
      let along, across;
      if (dir === 0) { along = ay - by; across = Math.abs(bx - ax); }
      else if (dir === 1) { along = by - ay; across = Math.abs(bx - ax); }
      else if (dir === 2) { along = ax - bx; across = Math.abs(by - ay); }
      else { along = bx - ax; across = Math.abs(by - ay); }
      if (along < 1) continue;
      const sc = along + across * 2;
      if (best < 0 || sc < bs) { best = e.slot; bs = sc; }
    }
    return best >= 0 ? best : fromSlot;
  }
  function navStep(fromSlot, step, scope) {
    const list = entities.filter((e) => focusable(e, scope)).sort((p, q) => readKey(p.ur) - readKey(q.ur));
    if (!list.length) return -1;
    const at = list.findIndex((e) => e.slot === fromSlot);
    if (at < 0) return step >= 0 ? list[0].slot : list[list.length - 1].slot;
    const n = list.length;
    return list[((at + step) % n + n) % n].slot;
  }

  function clickAction(e) {
    if (e.uiClickAct === 1) { if (!openScreen(entByName(e.uiClickArg))) console.warn('[ui] no screen named ' + e.uiClickArg); }
    else if (e.uiClickAct === 2) screenBack();
    else if (e.uiClickAct === 3) {
      const t = entByName(e.uiClickArg);
      if (t) showEnt(t, !(t.visible !== false && !leaving(t)));
    }
  }
  function activate(e) {
    if (!e || !e.active) return;
    if (uiName(e, 'field')) { uiFocus = e.slot; return; }
    if (uiName(e, 'checkbox') || uiName(e, 'toggle')) { e.btnToggled = e.btnToggled ? 0 : 1; return; }
    if (uiName(e, 'slider') || uiName(e, 'tabs')) return;
    if (uiName(e, 'dropdown')) { ddOpenOn(e); return; }
    if (uiName(e, 'slot')) { slotActivate(e); return; }
    if (entIsButton(e)) pressButton(e);
  }
  function drawFocusRing(e, q) {
    const t = themeOf(e);
    const ac = t >= 0 ? uiThemes[t].v[2] : 0x0070E0;
    const pad = Math.max(1, Math.round(3 * uiScaleY)), th = Math.max(1, Math.round(2 * uiScaleY));
    ctx.save();
    ctx.globalAlpha = uiAlphaMul;
    ctx.strokeStyle = rgb((ac >> 16) & 255, (ac >> 8) & 255, ac & 255);
    ctx.lineWidth = th;
    roundRectPath(q.x - pad, q.y - pad, q.w + pad * 2, q.h + pad * 2, uiRadius(e, q.w, q.h, 4 * uiScaleY) + pad);
    ctx.stroke();
    ctx.restore();
  }

  // Gamepads (standard mapping): 0 A, 1 B, 12..15 d-pad up / down / left / right.
  function padPoll() {
    for (let i = 0; i < 4; i++) padPrev[i] = padNow[i];
    padNow = [0, 0, 0, 0];
    const pads = (navigator.getGamepads && navigator.getGamepads()) || [];
    for (let i = 0; i < 4 && i < pads.length; i++) {
      const p = pads[i];
      if (!p || !p.connected) continue;
      let bits = 0;
      const map = [0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13, 14, 15];
      for (let b = 0; b < map.length; b++) if (p.buttons[map[b]] && p.buttons[map[b]].pressed) bits |= 1 << b;
      padNow[i] = bits;
    }
  }
  function padAxis(i, a) {
    const pads = (navigator.getGamepads && navigator.getGamepads()) || [];
    if (i < 0) { for (let k = 0; k < pads.length; k++) if (pads[k] && pads[k].connected) { i = k; break; } }
    const p = pads[i];
    if (!p || !p.connected) return 0;
    let v = 0;
    if (a <= 3) v = p.axes[a] || 0;
    else { const b = p.buttons[a === 4 ? 6 : 7]; v = b ? b.value : 0; }
    const dz = a <= 3 ? 0.24 : 0.12;
    if (Math.abs(v) < dz) return 0;
    return Math.sign(v) * Math.min(1, (Math.abs(v) - dz) / (1 - dz));
  }
  const padDown = (i, b) => { for (let k = 0; k < 4; k++) if ((i < 0 || i === k) && (padNow[k] & (1 << b))) return true; return false; };
  const padPressed = (i, b) => { for (let k = 0; k < 4; k++) if ((i < 0 || i === k) && (padNow[k] & ~padPrev[k] & (1 << b))) return true; return false; };
  function padNavDir(dt) {
    let dir = -1;
    if (padDown(-1, 10)) dir = 0; else if (padDown(-1, 11)) dir = 1;
    else if (padDown(-1, 12)) dir = 2; else if (padDown(-1, 13)) dir = 3;
    else {
      const x = padAxis(-1, 0), y = padAxis(-1, 1);
      if (Math.abs(y) > 0.55 && Math.abs(y) >= Math.abs(x)) dir = y < 0 ? 0 : 1;
      else if (Math.abs(x) > 0.55) dir = x < 0 ? 2 : 3;
    }
    if (dir < 0) { padNavHeld = -1; return -1; }
    if (dir !== padNavHeld) { padNavHeld = dir; padNavWait = 0.42; return dir; }
    padNavWait -= dt;
    if (padNavWait <= 0) { padNavWait = 0.12; return dir; }
    return -1;
  }

  // The quick dialog reads the pad before navTick does.
  let padPeeked = null;
  function padNavPeek() {
    padPoll();
    padPeeked = padNavDir(dtSeconds);
    return padPeeked;
  }
  function navTick() {
    escUsed = false;
    let pd;
    if (padPeeked !== null) { pd = padPeeked; padPeeked = null; }
    else { padPoll(); pd = padNavDir(dtSeconds); }
    if (navMouseX > -1e9 && (Math.abs(mouseX - navMouseX) > 3 || Math.abs(mouseY - navMouseY) > 3)) navShown = false;
    if (mousePressed) navShown = false;
    navMouseX = mouseX; navMouseY = mouseY;
    if (navFocus >= 0 && !focusable(entities[navFocus], navScope())) navFocus = -1;
    if (navShown && navFocus < 0) navFocus = navFirst(navScope());
    if (uiFocus >= 0) return;   // typing into a field
    if (ddOpen >= 0) { ddKeys(pd); return; }
    const scope = navScope();
    let dir = -1;
    if (scope) {
      if (keysPressed.has(VK.UP) || keysPressed.has(VK.W)) dir = 0;
      else if (keysPressed.has(VK.DOWN) || keysPressed.has(VK.S)) dir = 1;
      else if (keysPressed.has(VK.LEFT) || keysPressed.has(VK.A)) dir = 2;
      else if (keysPressed.has(VK.RIGHT) || keysPressed.has(VK.D)) dir = 3;
      if (pd >= 0) dir = pd;
    }
    if (keysPressed.has(VK.TAB)) dir = keysDown.has(VK.SHIFT) ? 5 : 4;
    if ((keysPressed.has(VK.ESCAPE) || padPressed(-1, 1)) && hold >= 0) {
      hold = -1;   // put a carried item back
      escUsed = true;
    } else if (keysPressed.has(VK.ESCAPE) || padPressed(-1, 1)) {
      // Back closes the dialog on top first, then goes back a screen
      const d = dialogTop();
      if (d) { showEnt(d, false); escUsed = true; } else if (screenBack()) escUsed = true;
    }
    const reveal = () => { if (navFocus < 0) navFocus = navFirst(navScope()); navShown = true; };
    if (dir >= 0) {
      const cur = entities[navFocus];
      if (!navShown || !cur) reveal();
      else if (uiName(cur, 'tabs') && (dir === 2 || dir === 3)) {
        const tv = cur.uiValue + (dir === 2 ? -1 : 1);
        if (tv >= 0 && tv < optionList(cur).length) uiSelect(cur, tv);
      } else if (uiName(cur, 'slider') && (dir === 2 || dir === 3)) {
        cur.uiValue = Math.max(0, Math.min(100, cur.uiValue + (dir === 2 ? -5 : 5)));
      } else if (dir >= 4) navFocus = navStep(navFocus, dir === 4 ? 1 : -1, scope);
      else navFocus = navPick(navFocus, dir, scope);
    }
    const confirm = keysPressed.has(VK.RETURN) || keysPressed.has(VK.SPACE) || padPressed(-1, 0);
    if (confirm && (scope || navShown)) {
      if (!navShown || navFocus < 0) reveal();
      else activate(entities[navFocus]);
    }
  }


  // ---------------------------------------------------------------------------
  // Widgets (same rules as host/ui_widgets.inl and engine/ui_canvas.nxa):
  // dropdowns, tabs, tooltips, dialogs, disabled elements, button pictures.
  // ---------------------------------------------------------------------------
  let dialogOrder = [];             // dialog ids in the order they opened; last on top
  let dialogFocusFrom = 0, dialogSeen = 0;
  let ddOpen = -1, ddHi = 0, ddFirst = 0, ddT = 0, ddMx = -1, ddMy = -1;
  let tipSlot = -1, tipTime = 0;
  let qd = null, qdAnswer = null, qdT = 0, qdHi = 0;   // the quick dialog a script opens
  let clickEaten = false;

  function optionList(e) {
    const out = String((e && e.uiOptions) || '').replace(/\r/g, '').split('\n');
    while (out.length && out[out.length - 1] === '') out.pop();
    return out;
  }
  function tabKids(e) { return entities.filter((c) => c && c.active && c !== e && c.parentSlot === e.slot); }
  function tabsApply(e, instant) {
    if (!e || !uiName(e, 'tabs')) return;
    tabKids(e).forEach((c, i) => {
      const on = i === e.uiValue;
      if (instant) c.visible = on; else showEnt(c, on);
    });
  }
  function uiSelect(e, i) {
    if (!e || !e.active) return;
    const n = optionList(e).length;
    i = n > 0 ? Math.max(0, Math.min(n - 1, i | 0)) : Math.max(0, i | 0);
    e.uiValue = Math.max(0, Math.min(100, i));
    tabsApply(e, false);
  }
  function themeAccent(e) {
    const t = themeOf(e);
    return t >= 0 ? uiThemes[t].v[2] : 0x0070E0;
  }
  const acCss = (c, a) => 'rgba(' + ((c >> 16) & 255) + ',' + ((c >> 8) & 255) + ',' + (c & 255) + ',' + (a === undefined ? 1 : a) + ')';
  const lt = (v, d) => Math.min(255, v + d);

  function dialogOpenEnt(e) { return !!(e && e.active && e.uiDialog && entShown(e) && !leaving(e)); }
  function dialogTop() {
    dialogOrder = dialogOrder.filter((id) => dialogOpenEnt(entById(id)));
    for (const e of entities) if (dialogOpenEnt(e) && !dialogOrder.includes(e.id)) dialogOrder.push(e.id);
    return dialogOrder.length ? entById(dialogOrder[dialogOrder.length - 1]) : null;
  }
  function navScope() { return dialogTop() || screenTop(); }
  // Focus moves into a dialog when it opens and back where it was when it closes.
  function widgetsTick() {
    const top = dialogTop();
    const id = top ? top.id : 0;
    if (id === dialogSeen) return;
    if (id) {
      if (!dialogSeen) dialogFocusFrom = navFocus >= 0 && entities[navFocus] ? entities[navFocus].id : 0;
      if (navFocus >= 0 && !isUnder(entities[navFocus], top)) navFocus = -1;
    } else {
      const back = entById(dialogFocusFrom);
      navFocus = back && navShown ? back.slot : -1;
      dialogFocusFrom = 0;
    }
    dialogSeen = id;
  }
  // Disabled, or behind a dialog: no hover, no clicks.
  function uiBlocked(e) {
    if (e.uiDisabled) return true;
    if (qd) return true;
    if (radialOpen >= 0) return true;
    const d = dialogTop();
    return !!(d && !isUnder(e, d));
  }
  function uiHits(e) { return uiMouseIn(e) && !uiBlocked(e); }
  // 0 normal, 1 hover (or focused), 2 pressed, 3 disabled
  function buttonState(e, sx, sy, sw, sh) {
    if (e.uiDisabled) return 3;
    const over = mouseX >= sx && mouseY >= sy && mouseX < sx + sw && mouseY < sy + sh && !uiBlocked(e);
    if (over && mouseDown) return 2;
    if (over || (navShown && navFocus === e.slot)) return 1;
    return 0;
  }
  const relImg = (p) => String(p || '').replace(/\\/g, '/');

  function drawChevron(cx, cy, size, up, color) {
    const s2 = Math.max(3, Math.trunc(size / 2)), dy = Math.max(2, Math.trunc(s2 / 2));
    ctx.save();
    ctx.strokeStyle = color;
    ctx.lineWidth = Math.max(1, Math.min(3, Math.trunc(2 * uiScaleY)));
    ctx.lineCap = 'round';
    ctx.lineJoin = 'round';
    ctx.beginPath();
    if (up) { ctx.moveTo(cx - s2, cy + dy); ctx.lineTo(cx, cy - dy); ctx.lineTo(cx + s2, cy + dy); }
    else { ctx.moveTo(cx - s2, cy - dy); ctx.lineTo(cx, cy + dy); ctx.lineTo(cx + s2, cy - dy); }
    ctx.stroke();
    ctx.restore();
  }
  // Widget surfaces sit on the track color (the theme's, or a dark default);
  // the element's own color is the accent.
  function widgetSurface(e) {
    const c = uiStyle(e, 5);
    return c < 0 ? [15, 15, 15] : unpackRgb(c);
  }
  const lumOf = (c) => (c[0] * 3 + c[1] * 6 + c[2]) / 10;
  // A step lighter on dark surfaces, darker on light ones.
  const stepC = (v, lum, amt) => lum > 150 ? Math.max(0, v - (amt >> 1)) : Math.min(255, v + amt);
  const stepRgb = (c, lum, a) => [stepC(c[0], lum, a), stepC(c[1], lum, a), stepC(c[2], lum, a)];
  const mixRgb = (a, b, f) => [a[0] + (b[0] - a[0]) * f | 0, a[1] + (b[1] - a[1]) * f | 0, a[2] + (b[2] - a[2]) * f | 0];
  const rgbaA = (c, a) => 'rgba(' + c[0] + ',' + c[1] + ',' + c[2] + ',' + a + ')';
  function widgetText(e, lum) {
    return uiTextRgb(e, lum > 150 ? [30, 30, 30] : [225, 225, 225]);
  }
  function ddInset() { return Math.max(2, Math.trunc(4 * uiScaleY)); }
  function softShadow(x, y, w, h, rad, size, alpha) {
    ctx.save();
    ctx.globalAlpha = uiAlphaMul * alpha;
    ctx.shadowColor = 'rgba(0,0,0,0.5)';
    ctx.shadowBlur = size * 1.6;
    ctx.shadowOffsetY = Math.trunc(size / 3);
    ctx.fillStyle = 'rgba(0,0,0,0.6)';
    roundRectPath(x, y, w, h, rad);
    ctx.fill();
    ctx.restore();
  }

  function drawDropdown(e, sx, sy, sw, sh) {
    const rad = uiRadius(e, sw, sh, Math.max(2, Math.trunc(4 * uiScaleY)));
    const st = buttonState(e, sx, sy, sw, sh);
    const open = ddOpen === e.slot;
    const surf = widgetSurface(e), lum = lumOf(surf);
    const ea = Math.max(0, Math.min(1, (e.a == null ? 255 : e.a) / 255));
    const fill = (st === 1 || st === 2 || open) ? stepRgb(surf, lum, 8) : surf;
    roundFill(sx, sy, sw, sh, rad, rgbaA(fill, ea));
    let edge = stepRgb(surf, lum, 41);
    if (st === 1 || st === 2) edge = stepRgb(edge, lum, 18);
    const bc = uiStyle(e, 4);
    if (bc >= 0) edge = unpackRgb(bc);
    if (open) edge = baseRgb(e);
    ctx.strokeStyle = rgbaA(edge, ea);
    ctx.lineWidth = 1;
    roundRectPath(sx + 0.5, sy + 0.5, sw - 1, sh - 1, rad);
    ctx.stroke();
    const pad = Math.max(6, uiLenW(12));
    const chev = Math.max(7, Math.trunc(sh * 26 / 100));
    const opts = optionList(e);
    const txt = opts[e.uiValue] || '';
    const tc = widgetText(e, lum);
    const muted = mixRgb(surf, tc, 0.55);
    widgetFont(e, sh);
    ctx.save();
    ctx.beginPath();
    ctx.rect(sx, sy, sw - chev - pad * 2, sh);
    ctx.clip();
    if (!txt) fxText(e.text || 'Choose...', sx + pad, sy + sh / 2, rgb(muted[0], muted[1], muted[2]));
    else fxText(txt, sx + pad, sy + sh / 2, rgb(tc[0], tc[1], tc[2]));
    ctx.restore();
    const cc = (open || st === 1) ? tc : muted;
    drawChevron(sx + sw - pad - chev / 2, sy + sh / 2, chev, open, rgb(cc[0], cc[1], cc[2]));
  }
  function ddOpenOn(e) {
    if (!optionList(e).length) return;
    ddOpen = e.slot; ddHi = e.uiValue; ddFirst = 0; ddT = 0;
  }
  // Where the open list sits: below the box, or above when there is no room.
  function ddLayout(e) {
    const q = uiScreenRect(e);
    const n = optionList(e).length;
    const rows = Math.min(8, n);
    const rh = Math.max(16, q.h);
    const gap = uiLenH(6) + ddInset();
    let y = q.y + q.h + gap;
    const gv = gameViewRect();
    if (y + rh * rows + gap > gv.y + gv.h && q.y - rh * rows - gap * 2 >= gv.y) y = q.y - gap - rh * rows;
    if (ddFirst > n - rows) ddFirst = n - rows;
    if (ddFirst < 0) ddFirst = 0;
    if (ddHi < ddFirst) ddFirst = ddHi;
    if (ddHi >= ddFirst + rows) ddFirst = ddHi - rows + 1;
    return { x: q.x, y, w: q.w, rh, rows, n };
  }
  function ddPick(i) {
    const e = entities[ddOpen];
    ddOpen = -1;
    if (!e || !e.active) return;
    if (i >= 0 && i !== e.uiValue) uiSelect(e, i);
  }
  // The list takes the wheel and every click while it is open.
  function ddPoll() {
    if (ddOpen < 0) return false;
    const e = entities[ddOpen];
    if (!e || !e.active || !entShown(e) || uiBlocked(e)) { ddOpen = -1; return false; }
    const L = ddLayout(e);
    const inside = mouseX >= L.x && mouseX < L.x + L.w && mouseY >= L.y && mouseY < L.y + L.rh * L.rows;
    if (inside && (mouseX !== ddMx || mouseY !== ddMy)) ddHi = Math.floor((mouseY - L.y) / L.rh) + ddFirst;
    ddMx = mouseX; ddMy = mouseY;
    if (mousePressed) {
      clickEaten = true;
      if (inside) ddPick(Math.floor((mouseY - L.y) / L.rh) + ddFirst);
      else ddOpen = -1;
    }
    return true;
  }
  function ddWheel(x, y, dir) {
    if (ddOpen < 0) return false;
    const e = entities[ddOpen];
    if (!e) return false;
    const L = ddLayout(e);
    ddFirst = Math.max(0, Math.min(L.n - L.rows, ddFirst - dir));
    return true;
  }
  function ddKeys(pd) {
    const e = entities[ddOpen];
    const n = optionList(e).length;
    if (keysPressed.has(VK.UP) || keysPressed.has(VK.W) || pd === 0) ddHi--;
    if (keysPressed.has(VK.DOWN) || keysPressed.has(VK.S) || pd === 1) ddHi++;
    ddHi = Math.max(0, Math.min(n - 1, ddHi));
    if (keysPressed.has(VK.RETURN) || keysPressed.has(VK.SPACE) || padPressed(-1, 0)) { ddPick(ddHi); return; }
    if (keysPressed.has(VK.ESCAPE) || padPressed(-1, 1)) { ddOpen = -1; escUsed = true; }
  }
  function drawDropdownList() {
    if (ddOpen < 0) return;
    const e = entities[ddOpen];
    if (!e || !e.active || !entShown(e)) { ddOpen = -1; return; }
    ddT = Math.min(1, ddT + dtSeconds / 0.14);
    const u = 1 - ddT, k = 1 - u * u * u;
    const L = ddLayout(e);
    const ip = ddInset();
    const lh = L.rh * L.rows + ip * 2;
    const ly = L.y - ip - (1 - k) * uiLenH(6);
    const rad = Math.max(2, Math.trunc(4 * uiScaleY));
    const surf = widgetSurface(e), lum = lumOf(surf);
    const bg = stepRgb(surf, lum, 21);
    textStyleBegin(e);
    ctx.save();
    ctx.globalAlpha = k;
    softShadow(L.x, ly, L.w, lh, rad, Math.max(4, Math.trunc(14 * uiScaleY)), 0.75);
    roundFill(L.x, ly, L.w, lh, rad, rgb(bg[0], bg[1], bg[2]));
    const be = stepRgb(bg, lum, 34);
    ctx.strokeStyle = rgb(be[0], be[1], be[2]);
    ctx.lineWidth = 1;
    roundRectPath(L.x + 0.5, ly + 0.5, L.w - 1, lh - 1, rad);
    ctx.stroke();
    const ac = baseRgb(e);
    const tc = widgetText(e, lum);
    const soft = mixRgb(bg, tc, 0.8);
    const hi = stepRgb(bg, lum, 24);
    const pad = Math.max(6, uiLenW(12));
    const opts = optionList(e);
    ctx.beginPath();
    ctx.rect(L.x, ly + 1, L.w, lh - 2);
    ctx.clip();
    widgetFont(e, L.rh);
    for (let i = 0; i < L.rows; i++) {
      const oi = ddFirst + i, ry = ly + ip + i * L.rh;
      if (oi === ddHi) roundFill(L.x + ip, ry, L.w - ip * 2, L.rh, rad / 2, rgb(hi[0], hi[1], hi[2]));
      let c = soft;
      if (oi === ddHi || oi === e.uiValue) c = tc;
      if (oi === e.uiValue) {
        // a check mark on the right
        const cs = Math.max(4, Math.trunc(L.rh * 22 / 100));
        const cx = L.x + L.w - pad - cs, cy = ry + L.rh / 2;
        ctx.save();
        ctx.strokeStyle = rgb(ac[0], ac[1], ac[2]);
        ctx.lineWidth = Math.max(1, Math.min(3, Math.trunc(2 * uiScaleY)));
        ctx.lineCap = 'round';
        ctx.lineJoin = 'round';
        ctx.beginPath();
        ctx.moveTo(cx - cs, cy);
        ctx.lineTo(cx - cs / 3, cy + cs * 2 / 3);
        ctx.lineTo(cx + cs, cy - cs * 2 / 3);
        ctx.stroke();
        ctx.restore();
      }
      fxText(opts[oi] || '', L.x + pad, ry + L.rh / 2, rgb(c[0], c[1], c[2]));
    }
    if (L.n > L.rows) {
      const inner = L.rh * L.rows;
      const th = inner * L.rows / L.n;
      const ty = ly + ip + (inner - th) * ddFirst / (L.n - L.rows);
      roundFill(L.x + L.w - 5, ty + 2, 3, th - 4, 1, rgbaA(tc, 0.25));
    }
    ctx.restore();
    textStyleEnd();
  }

  function drawTabs(e, sx, sy, sw, sh) {
    const opts = optionList(e);
    const n = opts.length;
    const rad = uiRadius(e, sw, sh, Math.max(2, Math.trunc(4 * uiScaleY)));
    const ea = Math.max(0, Math.min(1, (e.a == null ? 255 : e.a) / 255));
    const trk = widgetSurface(e), lum = lumOf(trk);
    roundFill(sx, sy, sw, sh, rad, rgbaA(trk, ea));
    const te = stepRgb(trk, lum, 41);
    ctx.strokeStyle = rgbaA(te, ea);
    ctx.lineWidth = 1;
    roundRectPath(sx + 0.5, sy + 0.5, sw - 1, sh - 1, rad);
    ctx.stroke();
    const tc = widgetText(e, lum);
    widgetFont(e, sh);
    if (n <= 0) {
      const m = mixRgb(trk, tc, 0.5);
      fxText('Add tabs in the Inspector', sx + uiLenW(12), sy + sh / 2, rgb(m[0], m[1], m[2]));
      return;
    }
    const line = Math.max(2, Math.trunc(2 * uiScaleY));
    const ac = baseRgb(e);
    // one tab's plate: square, but it keeps the strip's round corners
    const plate = (tx, tw, y, h, css) => {
      ctx.save();
      ctx.beginPath();
      ctx.rect(tx, y, tw, h);
      ctx.clip();
      roundFill(sx, sy, sw, sh, rad, css);
      ctx.restore();
    };
    const v = e.uiValue;
    const over = mouseX >= sx && mouseY >= sy && mouseX < sx + sw && mouseY < sy + sh && !uiBlocked(e);
    const pill = stepRgb(trk, lum, 41);
    for (let i = 0; i < n; i++) {
      const tx = sx + Math.floor(sw * i / n);
      const tw = sx + Math.floor(sw * (i + 1) / n) - tx;
      const hov = over && mouseX >= tx && mouseX < tx + tw;
      if (i === v) {
        plate(tx, tw, sy, sh, rgbaA(pill, ea));
        plate(tx, tw, sy, line, rgbaA(ac, ea));
      } else if (hov) {
        plate(tx, tw, sy + 1, sh - 2, rgbaA(stepRgb(trk, lum, 16), ea));
      }
      const c = i === v ? tc : mixRgb(trk, tc, hov ? 0.8 : 0.55);
      ctx.save();
      ctx.beginPath();
      ctx.rect(tx, sy, tw, sh);
      ctx.clip();
      const nw = ctx.measureText(opts[i]).width;
      fxText(opts[i], tx + (tw - nw) / 2, sy + sh / 2, rgb(c[0], c[1], c[2]));
      ctx.restore();
    }
    if (navShown && navFocus === e.slot && v >= 0 && v < n) {
      const ftx = sx + Math.floor(sw * v / n), ftw = sx + Math.floor(sw * (v + 1) / n) - ftx;
      ctx.strokeStyle = rgbaA(ac, 0.86);
      ctx.lineWidth = 1;
      roundRectPath(ftx + 2.5, sy + 2.5, ftw - 5, sh - 5, rad);
      ctx.stroke();
    }
  }
  function tabAt(e) {
    const q = uiScreenRect(e);
    const n = optionList(e).length;
    if (n <= 0 || q.w <= 0) return -1;
    return Math.max(0, Math.min(n - 1, Math.floor((mouseX - q.x) * n / q.w)));
  }
  // A click on a dropdown (opens it) or a tab (picks it). True when used.
  function widgetClick() {
    let hit = null;
    for (const e of entitiesByDepth()) {
      if (!entShown(e) || !uiHits(e)) continue;
      if (uiName(e, 'dropdown') || uiName(e, 'tabs')) hit = e;
      else if (entIsUi(e) && !uiName(e, 'panel') && !uiName(e, 'radial') && e.kind !== 'label' && e.kind !== 'ui_label') hit = null;
    }
    if (!hit) return false;
    if (uiName(hit, 'dropdown')) { ddOpenOn(hit); return true; }
    const t = tabAt(hit);
    if (t >= 0 && t !== hit.uiValue) uiSelect(hit, t);
    return true;
  }

  // An icon beside a button's text (or alone, centered).
  function drawIconCaption(e, sx, sy, sw, sh, txt, ha) {
    const img = images.get(relImg(e.uiIcon));
    const px = textFontPx(e, sh, false);
    let isz = px * 5 / 4;
    if (!txt) isz = Math.min(sh * 0.6, sw * 0.6);
    isz = Math.max(4, Math.min(sh - 4, isz));
    let gap = txt ? px * 2 / 5 : 0;
    ctx.font = (tStyle.face === FONT_FACE ? '600 ' : '') + px + 'px ' + tStyle.face;
    const tw = txt ? ctx.measureText(txt).width : 0;
    const group = isz + gap + tw;
    let gx = sx + (sw - group) / 2;
    if (ha === 0) gx = sx + uiLenW(10);
    if (ha === 2) gx = sx + sw - group - uiLenW(10);
    if (gx < sx + 2) gx = sx + 2;
    if (img && img.width) {
      ctx.save();
      ctx.imageSmoothingEnabled = !e.pixel;
      ctx.drawImage(img, gx, sy + (sh - isz) / 2, isz, isz);
      ctx.restore();
    }
    if (txt) {
      const tc = uiTextRgb(e, [230, 230, 230]);
      const tx = gx + isz + gap;
      fillTextBox(txt, tx, sy, Math.max(4, sx + sw - tx), sh, px, rgb(tc[0], tc[1], tc[2]), 0, 0, 0, 1, true);
    }
  }

  // The tooltip of what the mouse rests on (or what has focus).
  // ---- inventory slots (as host/ui_widgets.inl and engine/ui_canvas.nxa) ----
  let hold = -1, holdKeys = false, holdArmed = -1, holdPx = 0, holdPy = 0;
  const slotChangedIds = new Set();
  const isSlot = (e) => !!e && e.active && uiName(e, 'slot');
  function slotClear(e) { e.uiItem = ''; e.uiItemImg = ''; e.uiItemName = ''; e.uiItemCount = 0; }
  function slotsIn(where) {
    const w = entities[where];
    if (!w || !w.active) return [];
    if (isSlot(w)) return [w];
    return entities.filter((e) => isSlot(e) && e !== w && isUnder(e, w));
  }
  function slotMove(a, b, byPlayer) {
    const A = entities[a], B = entities[b];
    if (a === b || !isSlot(A) || !isSlot(B) || !A.uiItem || A.uiItemCount <= 0) return false;
    if (B.uiItem && B.uiItem === A.uiItem) {
      const n = Math.min(Math.max(0, B.uiStackMax - B.uiItemCount), A.uiItemCount);
      if (n <= 0) return false;
      B.uiItemCount += n; A.uiItemCount -= n;
      if (A.uiItemCount <= 0) slotClear(A);
    } else {
      for (const k of ['uiItem', 'uiItemImg', 'uiItemName', 'uiItemCount']) { const t = A[k]; A[k] = B[k]; B[k] = t; }
    }
    if (byPlayer) { slotChangedIds.add(A.id); slotChangedIds.add(B.id); }
    return true;
  }
  function slotGive(where, item, pic, name, n) {
    if (!item || n <= 0) return Math.max(0, n | 0);
    const slots = slotsIn(where);
    for (let pass = 0; pass < 2 && n > 0; pass++) {
      for (const e of slots) {
        if (n <= 0) break;
        if (pass === 0 && e.uiItem !== item) continue;
        if (pass === 1 && e.uiItem) continue;
        if (pass === 1) { e.uiItem = item; e.uiItemImg = pic || ''; e.uiItemName = name || ''; e.uiItemCount = 0; }
        const k = Math.min(n, Math.max(0, e.uiStackMax - e.uiItemCount));
        e.uiItemCount += k; n -= k;
        if (e.uiItemCount <= 0) slotClear(e);
      }
    }
    return n;
  }
  function slotTake(where, item, n) {
    const slots = slotsIn(where);
    let got = 0;
    for (let i = slots.length - 1; i >= 0 && got < n; i--) {
      const e = slots[i];
      if (!e.uiItem || (item && e.uiItem !== item)) continue;
      const k = Math.min(n - got, e.uiItemCount);
      e.uiItemCount -= k; got += k;
      if (e.uiItemCount <= 0) slotClear(e);
    }
    return got;
  }
  function slotTotal(where, item) {
    return slotsIn(where).reduce((t, e) => t + (e.uiItem && (!item || e.uiItem === item) ? e.uiItemCount : 0), 0);
  }
  function slotSet(s, item, pic, name, n) {
    const e = entities[s];
    if (!isSlot(e)) return;
    if (!item || n <= 0) { slotClear(e); return; }
    e.uiItem = item; e.uiItemImg = pic || ''; e.uiItemName = name || ''; e.uiItemCount = Math.min(n, e.uiStackMax);
  }
  function slotUnderMouse() {
    let hit = null;
    for (const e of entitiesByDepth()) {
      if (!e || !e.active || !entShown(e) || !uiHits(e)) continue;
      if (uiName(e, 'slot')) hit = e;
      else if (entIsUi(e) && !uiName(e, 'panel') && !uiName(e, 'radial') && e.kind !== 'label' && e.kind !== 'ui_label') hit = null;
    }
    return hit;
  }
  // Dragging items between slots. True while it uses the mouse.
  function slotsPoll() {
    const H = entities[hold];
    if (hold >= 0 && (!H || !H.active || !entShown(H) || !H.uiItem)) hold = -1;
    if (holdArmed >= 0) {
      if (!mouseDown) { const e = entities[holdArmed]; holdArmed = -1; if (e) clickAction(e); return true; }
      if (Math.abs(mouseX - holdPx) > 4 || Math.abs(mouseY - holdPy) > 4) { hold = holdArmed; holdKeys = false; holdArmed = -1; }
      return true;
    }
    if (hold >= 0 && !holdKeys) {
      if (mouseDown) return true;
      const t = slotUnderMouse();
      if (t && t.slot !== hold) slotMove(hold, t.slot, true);
      hold = -1;
      return true;
    }
    if (!mousePressed) return false;
    const s = slotUnderMouse();
    if (!s) { if (hold >= 0) { hold = -1; return true; } return false; }
    if (hold >= 0) { if (s.slot !== hold) slotMove(hold, s.slot, true); hold = -1; return true; }
    if (s.uiItem) { holdArmed = s.slot; holdPx = mouseX; holdPy = mouseY; } else clickAction(s);
    return true;
  }
  function slotActivate(e) {
    if (hold >= 0) { if (hold !== e.slot) slotMove(hold, e.slot, true); hold = -1; return; }
    if (e.uiItem) { hold = e.slot; holdKeys = true; return; }
    clickAction(e);
  }
  function blitFit(path, x, y, w, h, a) {
    const img = images.get(relImg(path));
    if (!img || !img.width || w < 2 || h < 2) return;
    let dw = w, dh = w * img.height / img.width;
    if (dh > h) { dh = h; dw = h * img.width / img.height; }
    ctx.save();
    ctx.globalAlpha *= a;
    ctx.drawImage(img, x + (w - dw) / 2, y + (h - dh) / 2, dw, dh);
    ctx.restore();
  }
  function slotCountText(n, x, y, w, h) {
    if (n <= 1) return;
    const px = Math.max(10, Math.round(h * 0.28));
    ctx.save();
    ctx.font = '600 ' + px + 'px ' + FONT_FACE;
    ctx.textAlign = 'right';
    ctx.textBaseline = 'bottom';
    const tx = x + w - h / 10, ty = y + h - h / 14;
    ctx.fillStyle = 'rgb(0,0,0)';
    ctx.fillText(String(n), tx + 1, ty + 1);
    ctx.fillText(String(n), tx - 1, ty + 1);
    ctx.fillStyle = 'rgb(240,240,240)';
    ctx.fillText(String(n), tx, ty);
    ctx.restore();
  }
  function drawSlot(e, sx, sy, sw, sh) {
    const rad = uiRadius(e, sw, sh, Math.max(2, Math.trunc(4 * uiScaleY)));
    const ea = Math.max(0, Math.min(1, (e.a == null ? 255 : e.a) / 255));
    const surf = widgetSurface(e), lum = lumOf(surf);
    const over = mouseX >= sx && mouseY >= sy && mouseX < sx + sw && mouseY < sy + sh && !uiBlocked(e);
    roundFill(sx, sy, sw, sh, rad, rgbaA(over ? stepRgb(surf, lum, 7) : surf, ea));
    let edge = stepRgb(surf, lum, 41);
    if (over) edge = stepRgb(edge, lum, 22);
    if ((hold >= 0 && (over || (holdKeys && navShown && navFocus === e.slot))) || hold === e.slot) edge = baseRgb(e);
    ctx.strokeStyle = rgbaA(edge, ea);
    ctx.lineWidth = 1;
    roundRectPath(sx + 0.5, sy + 0.5, sw - 1, sh - 1, rad);
    ctx.stroke();
    if (!e.uiItem) return;
    const pad = Math.max(2, sh * 0.14);
    const ia = hold === e.slot ? 0.35 * ea : ea;
    if (e.uiItemImg) blitFit(e.uiItemImg, sx + pad, sy + pad, sw - pad * 2, sh - pad * 2, ia);
    else {
      ctx.save();
      ctx.font = Math.max(9, Math.round(sh * 0.22)) + 'px ' + FONT_FACE;
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      ctx.fillStyle = 'rgba(210,210,210,' + ia + ')';
      ctx.fillText(e.uiItem, sx + sw / 2, sy + sh / 2 + builtinDrop());
      ctx.restore();
    }
    if (hold !== e.slot) slotCountText(e.uiItemCount, sx, sy, sw, sh);
  }
  function drawHeldItem() {
    const H = entities[hold];
    if (!H) return;
    const q = uiScreenRect(H);
    let x = mouseX - q.w / 2, y = mouseY - q.h / 2;
    if (holdKeys) {
      const f = entities[navFocus] || H;
      const fq = uiScreenRect(f);
      x = fq.x + q.w / 5; y = fq.y - q.h / 3;
    }
    const pad = q.h * 0.1;
    if (H.uiItemImg) blitFit(H.uiItemImg, x + pad, y + pad, q.w - pad * 2, q.h - pad * 2, 0.92);
    else {
      roundFill(x + pad, y + pad, q.w - pad * 2, q.h - pad * 2, 4, 'rgba(56,56,56,0.86)');
      ctx.save();
      ctx.font = Math.round(q.h * 0.22 + 1) + 'px ' + FONT_FACE;
      ctx.textAlign = 'center'; ctx.textBaseline = 'middle';
      ctx.fillStyle = 'rgb(225,225,225)';
      ctx.fillText(H.uiItem, x + q.w / 2, y + q.h / 2 + builtinDrop());
      ctx.restore();
    }
    slotCountText(H.uiItemCount, x, y, q.w, q.h);
  }

  // ---- radial menus ----
  let radialOpen = -1, radialMode = 0, radHi = -1, radT = 0, radPrev = -1, radLatch = -1;
  const radialPicked = new Set();
  function radialSlice(dx, dy, n) {
    if (n <= 0) return -1;
    let ang = Math.atan2(dx, -dy) * 180 / Math.PI;
    if (ang < 0) ang += 360;
    const w = 360 / n;
    let i = Math.floor((ang + w / 2) / w);
    if (i >= n) i -= n;
    return Math.max(0, i);
  }
  function radialHeld(e) {
    return (e.uiRadialKey > 0 && keysDown.has(e.uiRadialKey)) || (e.uiRadialPad >= 0 && padDown(-1, e.uiRadialPad));
  }
  function radialPick(e, i) {
    e.uiValue = i;
    radialPicked.add(e.id);
    clickAction(e);
  }
  // Opening on a held key, aiming, picking. True while one is open.
  function radialPoll() {
    let R = entities[radialOpen];
    if (radialOpen >= 0 && (!R || !R.active || R.uiDisabled)) { radialOpen = -1; R = null; }
    if (radialOpen < 0) {
      radPrev = -1;
      if (qd || ddOpen >= 0 || uiFocus >= 0) return false;
      for (const e of entitiesByDepth()) {
        if (!e || !e.active || !uiName(e, 'radial') || e.uiDisabled) continue;
        let held = radialHeld(e);
        if (radLatch === e.slot) { if (!held) radLatch = -1; held = false; }
        if (held) { radialOpen = e.slot; radialMode = 0; R = e; break; }
      }
      if (radialOpen < 0) return false;
    }
    if (radialOpen !== radPrev) { radPrev = radialOpen; radHi = -1; radT = 0; }
    const n = optionList(R).length;
    const q = uiScreenRect(R);
    const cx = q.x + q.w / 2, cy = q.y + q.h / 2, rr = Math.min(q.w, q.h) / 2;
    const dx = mouseX - cx, dy = mouseY - cy, d = Math.hypot(dx, dy);
    if (d > rr * 0.25) radHi = radialSlice(dx, dy, n);
    else if (radialMode === 1) radHi = -1;
    const ax = padAxis(-1, 0), ay = padAxis(-1, 1);
    if (Math.hypot(ax, ay) > 0.5) radHi = radialSlice(ax, ay, n);
    let pick = false, cancel = keysPressed.has(VK.ESCAPE) || padPressed(-1, 1) || mouseRightPressed();
    if (radialMode === 0) { if (!radialHeld(R)) pick = true; }
    else {
      if (mousePressed) { if (d > rr * 0.25 && d < rr * 1.2) pick = true; else cancel = true; }
      if (keysPressed.has(VK.RETURN) || padPressed(-1, 0)) pick = true;
    }
    if (cancel) { escUsed = true; radialOpen = -1; radLatch = R.slot; clickEaten = true; return true; }
    if (pick) {
      const hi = radHi;
      radialOpen = -1;
      radLatch = R.slot;
      clickEaten = true;
      if (hi >= 0 && hi < n) radialPick(R, hi);
    }
    return true;
  }
  function ringPath(cx, cy, r0, r1, a0, a1) {
    const s0 = (a0 - 90) * Math.PI / 180, s1 = (a1 - 90) * Math.PI / 180;
    ctx.beginPath();
    ctx.arc(cx, cy, r1, s0, s1);
    if (r0 > 0) ctx.arc(cx, cy, r0, s1, s0, true);
    else ctx.lineTo(cx, cy);
    ctx.closePath();
  }
  function drawRadialOpen() {
    const R = entities[radialOpen];
    if (!R) return;
    radT = Math.min(1, radT + dtSeconds / 0.12);
    const u = 1 - radT, k = 1 - u * u * u;
    const q = uiScreenRect(R);
    textStyleBegin(R);
    drawRadial(R, q.x, q.y, q.w, q.h, k, radHi);
    textStyleEnd();
    richOn = true;
  }
  function drawRadial(e, sx, sy, sw, sh, k, hi) {
    const full = Math.min(sw, sh) / 2;
    const rr = full * (0.86 + 0.14 * k);
    if (rr < 8) return;
    const r0 = rr * 0.4;
    const cx = sx + sw / 2, cy = sy + sh / 2;
    const a = ((e.a == null ? 255 : e.a) / 255) * k;
    if (a <= 0) return;
    const surf = widgetSurface(e), lum = lumOf(surf);
    ctx.save();
    ctx.globalAlpha *= a;
    softShadow(cx - rr, cy - rr, rr * 2, rr * 2, rr, Math.max(4, 16 * uiScaleY), 0.75);
    ctx.fillStyle = rgbaA(surf, 0.94);
    ringPath(cx, cy, r0 - 2, rr, 0, 360);
    ctx.fill();
    const opts = optionList(e);
    const n = opts.length;
    const tc = widgetText(e, lum);
    let px = e.fontPx > 0 ? Math.round(e.fontPx * uiScaleY) : Math.round(18 * uiScaleY);
    px = Math.max(9, Math.min(px, Math.trunc((rr - r0) * 0.3)));
    const ac = baseRgb(e);
    const slice = stepRgb(surf, lum, 33);
    if (n > 0) {
      const wdeg = 360 / n, mid = (r0 + rr) / 2;
      const gap = 4 * uiScaleY * 57.3 / mid;
      for (let i = 0; i < n; i++) {
        let a0 = i * wdeg - wdeg / 2 + gap / 2, a1 = a0 + wdeg - gap;
        if (n === 1) { a0 = 0; a1 = 360; }
        ctx.fillStyle = i === hi ? rgb(ac[0], ac[1], ac[2]) : rgb(slice[0], slice[1], slice[2]);
        ringPath(cx, cy, r0, rr - 3, a0, a1);
        ctx.fill();
        const md = i * wdeg * Math.PI / 180;
        const lx = cx + Math.sin(md) * mid, ly = cy - Math.cos(md) * mid;
        let col = mixRgb(surf, tc, 0.75);
        if (i === hi) col = lumOf(ac) > 170 ? [24, 24, 24] : [255, 255, 255];
        ctx.font = px + 'px ' + tStyle.face;
        ctx.textAlign = 'center';
        ctx.textBaseline = 'middle';
        fxText(opts[i], lx, ly, rgb(col[0], col[1], col[2]));
      }
    }
    const cr = r0 - 6;
    if (cr > 4) {
      const c = stepRgb(surf, lum, 21);
      ctx.fillStyle = rgb(c[0], c[1], c[2]);
      ringPath(cx, cy, 0, cr, 0, 360);
      ctx.fill();
    }
    let midText = e.text || '';
    if (hi >= 0 && hi < n) midText = opts[hi];
    if (n <= 0) midText = 'Add options in the Inspector';
    if (midText && cr > 8) {
      let mpx = px;
      ctx.font = mpx + 'px ' + tStyle.face;
      while (ctx.measureText(midText.replace(/\[[^\]]*\]/g, '')).width > cr * 2 - 8 && mpx > 9) { mpx--; ctx.font = mpx + 'px ' + tStyle.face; }
      ctx.textAlign = 'center';
      ctx.textBaseline = 'middle';
      fxText(midText, cx, cy, rgb(tc[0], tc[1], tc[2]));
    }
    ctx.restore();
  }

  // A tooltip: the element's own, else the name of what a slot holds.
  function tipText(e) {
    if (!e) return '';
    if (e.uiTooltip) return e.uiTooltip;
    if (uiName(e, 'slot') && e.uiItem) return e.uiItemName || e.uiItem;
    return '';
  }
  function tipTarget() {
    if (navShown) {
      const f = entities[navFocus];
      return f && hold < 0 && tipText(f) ? f : null;
    }
    if (hold >= 0 || holdArmed >= 0 || radialOpen >= 0) return null;
    let hit = null;
    for (const e of entitiesByDepth()) {
      if (!entIsUi(e) || !entShown(e) || (e.ur && e.ur.op !== undefined && e.ur.op <= 0.05)) continue;
      if (uiMouseIn(e)) hit = e;
    }
    let guard = 0;
    while (hit && guard++ < 32) {
      if (tipText(hit)) {
        if (qd) return null;
        const d = dialogTop();
        if (d && !isUnder(hit, d)) return null;
        return hit;
      }
      hit = hit.parentSlot >= 0 ? entities[hit.parentSlot] : null;
    }
    return null;
  }
  function wrapLines(text, maxw) {
    const words = String(text || '').split(' ');
    const lines = [];
    let line = '';
    for (const w of words) {
      const test = line ? line + ' ' + w : w;
      if (line && ctx.measureText(test).width > maxw) { lines.push(line); line = w; } else line = test;
    }
    if (line) lines.push(line);
    return lines;
  }
  function drawTooltip() {
    if (ddOpen >= 0) { tipSlot = -1; return; }
    const t = tipTarget();
    const slot = t ? t.slot : -1;
    if (slot !== tipSlot || mouseDown) { tipSlot = slot; tipTime = 0; } else tipTime += dtSeconds;
    if (!t || tipTime < 0.5) return;
    const k = Math.min(1, (tipTime - 0.5) / 0.12);
    const px = Math.max(11, Math.round(13 * uiScaleY));
    ctx.save();
    ctx.font = px + 'px ' + FONT_FACE;
    ctx.textBaseline = 'top';
    ctx.textAlign = 'left';
    const pad = px * 2 / 3;
    const maxw = Math.max(160, 300 * uiScaleY);
    const tip = tipText(t);
    const rb = richBlock(tip, 'rgb(220,220,220)', px, maxw);
    const lines = rb ? [] : wrapLines(tip, maxw);
    let bw = rb ? rb.w : 0;
    for (const l of lines) bw = Math.max(bw, ctx.measureText(l).width);
    const lh = px + 4;
    const w = bw + pad * 2, h = rb ? rb.h + pad * 2 - 4 : lh * lines.length + pad * 2 - 4;
    let x = mouseX + 14, y = mouseY + 22;
    if (navShown) { const q = uiScreenRect(t); x = q.x; y = q.y + q.h + uiLenH(6); }
    const gv = gameViewRect();
    if (x + w > gv.x + gv.w - 4) x = gv.x + gv.w - 4 - w;
    if (y + h > gv.y + gv.h - 4) y = mouseY - h - 10;
    if (x < gv.x + 4) x = gv.x + 4;
    if (y < gv.y + 4) y = gv.y + 4;
    ctx.globalAlpha = 0.94 * k;
    const rad = Math.max(2, 4 * uiScaleY);
    softShadow(x, y, w, h, rad, px / 2 + 2, 0.5);
    roundFill(x, y, w, h, rad, 'rgb(36,36,36)');
    ctx.strokeStyle = 'rgb(70,70,70)';
    ctx.lineWidth = 1;
    roundRectPath(x + 0.5, y + 0.5, w - 1, h - 1, rad);
    ctx.stroke();
    ctx.fillStyle = 'rgb(220,220,220)';
    if (rb) richDraw(rb.toks, rb.lines, x + pad, y + pad - 2, rb.w, 0);
    lines.forEach((l, i) => ctx.fillText(l, x + pad, y + pad - 1 + i * lh + builtinDrop()));
    ctx.restore();
  }

  // ---- the quick dialog: dialog(title, text, buttons) ----
  function qdLabels() { return String(qd.buttons || 'OK').split(',').map((s) => s.trim()); }
  function qdClose(answer) { qdAnswer = answer; qd = null; }
  function qdLayout() {
    const gv = gameViewRect();
    const s = uiScaleY;
    const w = Math.min(460 * s, gv.w - 24);
    const pad = 24 * s;
    ctx.font = Math.max(11, Math.round(15 * s)) + 'px ' + FONT_FACE;
    const tpx = Math.max(11, Math.round(15 * s));
    const rb = qd.text ? richBlock(qd.text, '#fff', tpx, Math.max(40, w - pad * 2)) : null;
    const lines = qd.text && !rb ? wrapLines(qd.text, Math.max(40, w - pad * 2)) : [];
    const lh = tpx + 5;
    const bh = Math.max(22, 34 * s);
    const titleH = 34 * s;
    const h = pad + titleH + (rb ? rb.h + 5 : lines.length * lh) + pad + bh + pad;
    const x = gv.x + (gv.w - w) / 2, y = gv.y + (gv.h - h) / 2;
    return { x, y, w, h, pad, lines, lh, bh, titleH, by: y + h - pad - bh, rich: !!rb, tpx };
  }
  // Button k's box: right-aligned, the first one on the right.
  function qdButtonBox(L, k) {
    const s = uiScaleY, gap = 10 * s, px = Math.max(10, Math.round(14 * s));
    ctx.font = (600) + ' ' + px + 'px ' + FONT_FACE;
    let right = L.x + L.w - L.pad, bx = 0, bw = 0;
    const labs = qdLabels();
    for (let j = 0; j <= k; j++) {
      bw = Math.max(90 * s, ctx.measureText(labs[j]).width + px * 2);
      bx = right - bw;
      right = bx - gap;
    }
    return { x: bx, w: bw };
  }
  // Mouse and keys go to the quick dialog while it is up. True when it is.
  function qdPoll(pd) {
    if (!qd) return false;
    escUsed = false;
    const labs = qdLabels(), n = labs.length;
    const L = qdLayout();
    if (mousePressed && qdT > 0.3) {
      for (let k = 0; k < n; k++) {
        const b = qdButtonBox(L, k);
        if (mouseX >= b.x && mouseX < b.x + b.w && mouseY >= L.by && mouseY < L.by + L.bh) { qdClose(labs[k]); return true; }
      }
    }
    // buttons run right to left, so Left goes to the next one; arrows stop at the ends
    if (keysPressed.has(VK.LEFT) || keysPressed.has(VK.A) || pd === 2) { if (qdHi < n - 1) qdHi++; }
    if (keysPressed.has(VK.RIGHT) || keysPressed.has(VK.D) || pd === 3) { if (qdHi > 0) qdHi--; }
    if (keysPressed.has(VK.TAB)) qdHi = (qdHi + 1) % n;
    if (keysPressed.has(VK.RETURN) || keysPressed.has(VK.SPACE) || padPressed(-1, 0)) { qdClose(labs[qdHi]); return true; }
    if (keysPressed.has(VK.ESCAPE) || padPressed(-1, 1)) { qdClose(labs[n - 1]); escUsed = true; }
    return true;
  }
  function drawQDialog() {
    if (!qd) return;
    qdT = Math.min(1, qdT + dtSeconds / 0.24);
    const u = 1 - qdT, k = 1 - u * u * u;
    const c1 = 1.6, v = qdT - 1, pop = 1 + (c1 + 1) * v * v * v + c1 * v * v;
    const L = qdLayout();
    const gv = gameViewRect();
    const s = uiScaleY;
    ctx.save();
    ctx.fillStyle = 'rgba(5,5,5,' + (160 / 255 * k) + ')';
    ctx.fillRect(gv.x, gv.y, gv.w, gv.h);
    let pc = 0x242424, bc = 0x383838, ac = 0x0070E0, tc = 0xE1E1E1;
    if (uiThemes.length) { const tv = uiThemes[0].v; pc = tv[0]; bc = tv[1]; ac = tv[2]; tc = tv[4]; }
    const sc = 0.94 + 0.06 * pop;
    const cw = L.w * sc, ch = L.h * sc;
    const rise = (1 - pop) * 16 * s;
    const cx = L.x + (L.w - cw) / 2, cy = L.y + (L.h - ch) / 2 + rise;
    const rad = Math.max(2, 4 * s);
    const [pr, pg, pb] = unpackRgb(pc);
    ctx.globalAlpha = k;
    softShadow(cx, cy, cw, ch, rad, Math.max(4, 18 * s), 1);
    roundFill(cx, cy, cw, ch, rad, rgb(pr, pg, pb));
    ctx.strokeStyle = rgb(lt(pr, 34), lt(pg, 34), lt(pb, 34));
    ctx.lineWidth = 1;
    roundRectPath(cx + 0.5, cy + 0.5, cw - 1, ch - 1, rad);
    ctx.stroke();
    const ox = (cw - L.w) / 2, oy = cy - L.y - (ch - L.h) / 2;
    const [tr, tg, tb] = unpackRgb(tc);
    ctx.textBaseline = 'top';
    ctx.textAlign = 'left';
    ctx.font = '600 ' + Math.max(13, Math.round(20 * s)) + 'px ' + FONT_FACE;
    ctx.fillStyle = rgb(tr, tg, tb);
    ctx.fillText(qd.title || '', L.x + L.pad + ox, L.y + L.pad + oy + builtinDrop());
    ctx.font = Math.max(11, Math.round(15 * s)) + 'px ' + FONT_FACE;
    ctx.fillStyle = rgb(tr * 3 >> 2, tg * 3 >> 2, tb * 3 >> 2);
    L.lines.forEach((l, i) => ctx.fillText(l, L.x + L.pad + ox, L.y + L.pad + L.titleH + oy + i * L.lh + builtinDrop()));
    if (L.rich) {
      const rb = richBlock(qd.text, rgb(tr * 3 >> 2, tg * 3 >> 2, tb * 3 >> 2), L.tpx, Math.max(40, L.w - L.pad * 2));
      if (rb) richDraw(rb.toks, rb.lines, L.x + L.pad + ox, L.y + L.pad + L.titleH + oy, rb.w, 0);
    }
    const labs = qdLabels();
    for (let j = 0; j < labs.length; j++) {
      const b = qdButtonBox(L, j);
      const bx = b.x + ox, by = L.by + oy;
      const hov = mouseX >= b.x && mouseX < b.x + b.w && mouseY >= L.by && mouseY < L.by + L.bh;
      let [fr, fg, fb] = unpackRgb(j === 0 ? ac : bc);
      if (hov) { fr = lt(fr, 16); fg = lt(fg, 16); fb = lt(fb, 16); }
      const brad = Math.max(2, 4 * s);
      roundFill(bx, by, b.w, L.bh, brad, rgb(fr, fg, fb));
      if (j === qdHi && qdT >= 1) {
        const rp = 3 * s;
        ctx.strokeStyle = acCss(ac, 0.8);
        ctx.lineWidth = 2;
        roundRectPath(bx - rp, by - rp, b.w + rp * 2, L.bh + rp * 2, brad + rp);
        ctx.stroke();
        ctx.lineWidth = 1;
      }
      const px = Math.max(10, Math.round(14 * s));
      ctx.font = '600 ' + px + 'px ' + FONT_FACE;
      ctx.fillStyle = 'rgb(255,255,255)';
      ctx.textBaseline = 'middle';
      const lw = ctx.measureText(labs[j]).width;
      ctx.fillText(labs[j], bx + (b.w - lw) / 2, by + L.bh / 2 + builtinDrop());
      ctx.textBaseline = 'top';
    }
    ctx.restore();
  }
  function overlaysDraw() {
    richOn = true;
    drawHeldItem();
    drawRadialOpen();
    drawDropdownList();
    drawTooltip();
    drawQDialog();
    richOn = false;
  }

  const api = {
    VK,
    eng_self: () => selfSlot,
    eng_set_self: (s) => { selfSlot = s; },
    eng_dt_seconds: () => dtSeconds,
    eng_log: (msg) => console.log(msg),
    key_down: (vk) => keysDown.has(vk),
    ent_x: (s) => entities[s]?.x ?? 0,
    ent_y: (s) => entities[s]?.y ?? 0,
    ent_w: (s) => entities[s]?.w ?? 0,
    ent_h: (s) => entities[s]?.h ?? 0,
    ent_name: (s) => entities[s]?.name ?? '',
    ent_kind: (s) => entities[s]?.kind ?? '',
    ent_set_x: (s, v) => {
      const e = entities[s];
      if (!e) return;
      const nv = v | 0;
      const dx = nv - e.x;
      if (dx === 0) return;
      e.x = nv;
      propagateDelta(s, dx, 0);
    },
    ent_set_y: (s, v) => {
      const e = entities[s];
      if (!e) return;
      const nv = v | 0;
      const dy = nv - e.y;
      if (dy === 0) return;
      e.y = nv;
      propagateDelta(s, 0, dy);
    },
    ent_destroy: (s) => { if (entities[s]) entities[s].active = false; },
    ent_first_overlap: entFirstOverlap,
    ent_active: (s) => !!(entities[s] && entities[s].active),
    ent_text: (s) => entities[s]?.text ?? '',
    ent_set_text: (s, v) => { if (entities[s]) entities[s].text = String(v ?? ''); },
    ent_ui_value: (s) => entities[s]?.uiValue ?? 0,
    ent_set_ui_value: (s, v) => {
      if (entities[s]) entities[s].uiValue = Math.max(0, Math.min(100, v | 0));
    },
    ent_button_toggled: (s) => entities[s]?.btnToggled ?? 0,
    ent_set_button_toggled: (s, v) => { if (entities[s]) entities[s].btnToggled = v ? 1 : 0; },
    ent_iter_next: (start) => {
      for (let i = Math.max(0, start); i < entities.length; i++) {
        if (entities[i] && entities[i].active) return i;
      }
      return -1;
    },
    emit_burst: (path, x, y, z, r, g, b, hd) => {
      const img = burstImage(path);
      if (!img) return 0;
      let made = 0;
      for (let i = 0; i < 18; i++) {
        made += partSpawn(img, x, y, 28, 120, 50, 0.7, r | 0, g | 0, b | 0, 255);
      }
      return made;
    },
    key_pressed: (vk) => keysPressed.has(vk),
    ent_visible: (s) => (entities[s] && entities[s].visible !== false) ? 1 : 0,
    ui_show: (s) => showEnt(entities[s], true),
    ui_hide: (s) => showEnt(entities[s], false),
    ui_toggle: (s) => { const e = entities[s]; if (e) showEnt(e, e.visible === false); },
    ui_show_named: (n) => showEnt(entByName(n), true),
    ui_hide_named: (n) => showEnt(entByName(n), false),
    ui_toggle_named: (n) => { const e = entByName(n); if (e) showEnt(e, !(e.visible !== false && !leaving(e))); },
    ui_animating: (s) => (entities[s] && entities[s].mo && entities[s].mo.anim) ? 1 : 0,
    open_screen: (n) => openScreen(entByName(n)) ? 1 : 0,
    open_screen_slot: (s) => openScreen(entities[s]) ? 1 : 0,
    screen_back: () => screenBack() ? 1 : 0,
    current_screen: () => { const e = screenTop(); return e ? e.slot : -1; },
    screen_depth: () => { screensPrune(); return screenStack.length; },
    tween: (s, what, to, secs, easeName) => tweenStart(entities[s], String(what), to, secs, easeName),
    tween_stop: (s, what) => { tweens = tweens.filter((t) => !(t.e === entities[s] && (!what || t.prop === what))); },
    tweening: (s) => tweens.some((t) => t.e === entities[s]) ? 1 : 0,
    ui_selected: (s) => entities[s]?.uiValue ?? 0,
    ui_select: (s, i) => uiSelect(entities[s], i),
    ui_selected_text: (s) => { const e = entities[s]; return e ? (optionList(e)[e.uiValue] || '') : ''; },
    slot_item: (s) => entities[s]?.uiItem ?? '',
    slot_count: (s) => entities[s]?.uiItemCount ?? 0,
    slot_picture: (s) => entities[s]?.uiItemImg ?? '',
    slot_name: (s) => entities[s]?.uiItemName ?? '',
    slot_set: (s, item, pic, n) => slotSet(s, String(item || ''), String(pic || ''), '', n | 0),
    slot_set_name: (s, name) => { if (entities[s]) entities[s].uiItemName = String(name || ''); },
    slot_clear: (s) => slotSet(s, '', '', '', 0),
    slot_give: (w, item, pic, n) => slotGive(w, String(item || ''), String(pic || ''), '', n | 0),
    slot_give_named: (w, item, pic, name, n) => slotGive(w, String(item || ''), String(pic || ''), String(name || ''), n | 0),
    slot_take: (w, item, n) => slotTake(w, String(item || ''), n | 0),
    slot_total: (w, item) => slotTotal(w, String(item || '')),
    slot_move: (a, b) => slotMove(a, b, false) ? 1 : 0,
    slot_changed: (s) => { const e = entities[s]; if (!e || !slotChangedIds.has(e.id)) return 0; slotChangedIds.delete(e.id); return 1; },
    radial_open: (s) => { const e = entities[s]; if (e && uiName(e, 'radial')) { radialOpen = s; radialMode = 1; } },
    radial_close: () => { radialOpen = -1; },
    radial_is_open: (s) => radialOpen === s ? 1 : 0,
    radial_choice: (s) => entities[s]?.uiValue ?? 0,
    radial_choice_text: (s) => { const e = entities[s]; return e ? (optionList(e)[e.uiValue] || '') : ''; },
    radial_picked: (s) => { const e = entities[s]; if (!e || !radialPicked.has(e.id)) return 0; radialPicked.delete(e.id); return 1; },
    ui_options: (s) => entities[s]?.uiOptions ?? '',
    ui_set_options: (s, v) => { const e = entities[s]; if (e) { e.uiOptions = String(v ?? ''); if (uiName(e, 'tabs')) tabsApply(e, false); } },
    ui_set_disabled: (s, on) => { if (entities[s]) entities[s].uiDisabled = on ? 1 : 0; },
    ui_disabled: (s) => entities[s]?.uiDisabled ?? 0,
    ui_set_tooltip: (s, v) => { if (entities[s]) entities[s].uiTooltip = String(v ?? ''); },
    dialog: (title, text, buttons) => {
      qd = { title: String(title ?? ''), text: String(text ?? ''), buttons: String(buttons || 'OK') };
      qdAnswer = null; qdT = 0; qdHi = 0; ddOpen = -1;
    },
    dialog_open: () => qd ? 1 : 0,
    dialog_answer: () => { const a = qdAnswer; qdAnswer = null; return a == null ? '' : a; },
    ui_focused: () => navFocus,
    ui_focus_on: (s) => { navFocus = s; navShown = true; },
    pad_connected: (i) => { const p = (navigator.getGamepads && navigator.getGamepads()) || []; return !!(p[i] && p[i].connected); },
    pad_down: (i, b) => padDown(i, b),
    pad_pressed: (i, b) => padPressed(i, b),
    pad_axis: (i, a) => padAxis(i, a),
    sfx_play: (path) => {
      const h = playClip(path, { slot: -1, loop: false, spatial: false });
      if (h) liveSounds.push(h);
      return h ? 1 : 0;
    },
    sfx_play_at: (path, x, y) => {
      const h = playClip(path, { slot: -1, loop: false, spatial: true, x: x, y: y, range: 800 });
      if (h) liveSounds.push(h);
      return h ? 1 : 0;
    }
  };

  let audioCtx = null;
  const clipCache = new Map();
  const liveSounds = [];

  function sfxMaster() {
    const n = window.EYESCIRE_SFX;
    if (typeof n === 'number') return Math.max(0, Math.min(100, n)) / 100;
    return 1;
  }

  function ensureAudio() {
    const AC = window.AudioContext || window.webkitAudioContext;
    if (!AC) return null;
    if (!audioCtx) audioCtx = new AC();
    if (audioCtx.state === 'suspended') audioCtx.resume();
    return audioCtx;
  }

  function listenerXY() {
    snapToMainCamera();
    const gv = gameViewRect();
    const zoom = camZoom > 0 ? camZoom : 1;
    return { x: camX + gv.w / zoom / 2, y: camY + gv.h / zoom / 2 };
  }

  function loadClip(path) {
    const key = String(path || '').replace(/\\/g, '/');
    if (clipCache.has(key)) return clipCache.get(key);
    const job = fetch(key).then((r) => {
      if (!r.ok) throw new Error('missing');
      return r.arrayBuffer();
    }).then((buf) => {
      const ctx = ensureAudio();
      if (!ctx) throw new Error('no audio');
      return ctx.decodeAudioData(buf);
    });
    clipCache.set(key, job);
    return job;
  }

  function placeSound(handle, x, y, spatial, range) {
    if (!handle.gain || !handle.pan) return;
    let atten = 1;
    let pan = 0;
    if (spatial) {
      const ear = listenerXY();
      const dx = x - ear.x;
      const dy = y - ear.y;
      const dist = Math.hypot(dx, dy);
      const r = range > 0 ? range : 800;
      atten = Math.max(0, 1 - dist / r);
      pan = Math.max(-1, Math.min(1, dx / (r * 0.5)));
    }
    handle.gain.gain.value = sfxMaster() * atten;
    handle.pan.pan.value = pan;
    handle.x = x;
    handle.y = y;
    handle.spatial = spatial ? 1 : 0;
    handle.range = range > 0 ? range : 800;
  }

  function stopSound(handle) {
    handle.dead = true;
    if (handle.src) {
      try { handle.src.stop(); } catch (e) { /* already ended */ }
    }
  }

  function playClip(path, opts) {
    const key = String(path || '').replace(/\\/g, '/');
    if (!key) return null;
    const handle = {
      slot: opts.slot, path: key, loop: opts.loop ? 1 : 0,
      src: null, gain: null, pan: null, dead: false,
      x: opts.x || 0, y: opts.y || 0,
      spatial: opts.spatial ? 1 : 0, range: opts.range > 0 ? opts.range : 800
    };
    loadClip(key).then((buffer) => {
      if (handle.dead || !audioCtx) return;
      const src = audioCtx.createBufferSource();
      src.buffer = buffer;
      src.loop = !!opts.loop;
      const gain = audioCtx.createGain();
      const pan = audioCtx.createStereoPanner();
      src.connect(gain);
      gain.connect(pan);
      pan.connect(audioCtx.destination);
      handle.src = src;
      handle.gain = gain;
      handle.pan = pan;
      placeSound(handle, handle.x, handle.y, handle.spatial, handle.range);
      src.onended = () => { handle.dead = true; };
      src.start();
    }).catch(() => {
      handle.dead = true;
      console.warn('[sfx] could not play', key);
    });
    return handle;
  }

  function startEntitySounds() {
    for (const h of liveSounds) if (h.slot >= 0) stopSound(h);
    for (let i = liveSounds.length - 1; i >= 0; i--) {
      if (liveSounds[i].slot >= 0) liveSounds.splice(i, 1);
    }
    entities.forEach((e, i) => {
      if (!e || !e.active || !e.sound) return;
      const h = playClip(e.sound, {
        slot: i, loop: e.soundLoop,
        x: e.x + e.w / 2, y: e.y + e.h / 2,
        spatial: true, range: e.soundRange
      });
      if (h) liveSounds.push(h);
    });
  }

  function sfxTick() {
    ensureAudio();
    for (let i = liveSounds.length - 1; i >= 0; i--) {
      const h = liveSounds[i];
      if (h.dead) { liveSounds.splice(i, 1); continue; }
      if (h.slot >= 0) {
        const e = entities[h.slot];
        if (!e || !e.active || !e.sound) { stopSound(h); liveSounds.splice(i, 1); continue; }
        placeSound(h, e.x + e.w / 2, e.y + e.h / 2, true, e.soundRange || 800);
      } else if (h.spatial) {
        placeSound(h, h.x, h.y, true, h.range);
      } else {
        placeSound(h, 0, 0, false, 800);
      }
    }
  }

  function dispatchScripts(phase) {
    for (let s = api.ent_iter_next(0); s >= 0; s = api.ent_iter_next(s + 1)) {
      const e = entities[s];
      if (!e.script) continue;
      const mod = scriptModules[e.script];
      if (!mod) continue;
      api.eng_set_self(s);
      if (phase === 'init' && mod.script_init) mod.script_init(api);
      if (phase === 'update' && mod.script_update) mod.script_update(api);
    }
    api.eng_set_self(-1);
  }

  function resizeCanvas() {
    const parent = canvas.parentElement || document.body;
    viewW = Math.max(1, parent.clientWidth | 0);
    viewH = Math.max(1, parent.clientHeight | 0);
    canvas.width = viewW;
    canvas.height = viewH;
  }

  function frame(now) {
    if (!running) return;
    dtSeconds = Math.min(0.05, (now - lastTime) / 1000 || 1 / 60);
    lastTime = now;
    behaveTick(dtSeconds);
    uiLayoutGameView();
    reactTick();
    pollButtons();
    pollWidgets();
    dispatchScripts('update');
    sfxTick();
    animTick();
    drawScene();
    mousePressed = false;
    mouseRightHit = false;
    keysPressed.clear();
    requestAnimationFrame(frame);
  }

  function bindInput() {
    window.addEventListener('keydown', (ev) => {
      if (!keysDown.has(ev.keyCode) && uiFocus < 0) keysPressed.add(ev.keyCode);
      keysDown.add(ev.keyCode);
      if (ev.keyCode === VK.TAB || ev.keyCode === VK.SPACE || (ev.keyCode >= 37 && ev.keyCode <= 40)) ev.preventDefault();
      if (uiFocus >= 0 && entities[uiFocus]) {
        const e = entities[uiFocus];
        if (ev.key === 'Backspace') {
          e.text = (e.text || '').slice(0, -1);
          ev.preventDefault();
        } else if (ev.key === 'Enter' || ev.key === 'Escape') {
          uiFocus = -1;
          ev.preventDefault();
        } else if (ev.key.length === 1 && (e.text || '').length < 80) {
          e.text = (e.text || '') + ev.key;
          ev.preventDefault();
        }
        return;
      }
      if (ev.keyCode === VK.ESCAPE) ev.preventDefault();
    });
    window.addEventListener('keyup', (ev) => keysDown.delete(ev.keyCode));
    window.addEventListener('blur', () => { keysDown.clear(); mouseDown = false; });
    canvas.addEventListener('mousemove', (ev) => {
      const box = canvas.getBoundingClientRect();
      const sx = box.width > 0 ? canvas.width / box.width : 1;
      const sy = box.height > 0 ? canvas.height / box.height : 1;
      mouseX = (ev.clientX - box.left) * sx;
      mouseY = (ev.clientY - box.top) * sy;
    });
    canvas.addEventListener('mousedown', (ev) => {
      if (ev.button === 2) mouseRightHit = true;
      if (ev.button !== 0) return;
      mouseDown = true;
      mousePressed = true;
    });
    canvas.addEventListener('mouseup', (ev) => {
      if (ev.button !== 0) return;
      mouseDown = false;
    });
    canvas.addEventListener('wheel', (ev) => {
      const box = canvas.getBoundingClientRect();
      const sx = box.width > 0 ? canvas.width / box.width : 1;
      const sy = box.height > 0 ? canvas.height / box.height : 1;
      const x = (ev.clientX - box.left) * sx, y = (ev.clientY - box.top) * sy;
      if (ev.deltaY === 0 && ev.deltaX === 0) return;
      const d = ev.deltaY !== 0 ? ev.deltaY : ev.deltaX;
      if (ddWheel(x, y, d > 0 ? -1 : 1) || uiScrollAt(x, y, d > 0 ? -1 : 1)) ev.preventDefault();
    }, { passive: false });
    canvas.addEventListener('mouseleave', () => { mouseX = -1; mouseY = -1; mouseDown = false; });
  }

  async function start(opts) {
    canvas = opts.canvas;
    ctx = canvas.getContext('2d');
    canvas.setAttribute('tabindex', '0');
    canvas.addEventListener('click', () => canvas.focus());
    canvas.addEventListener('pointerdown', () => { ensureAudio(); });
    canvas.focus();
    projectName = opts.projectName || 'Game';
    scriptModules = opts.scripts || {};
    bindInput();
    loadScene(opts.scene);
    resizeCanvas();
    window.addEventListener('resize', () => { resizeCanvas(); });
    await preloadImages();
    await preloadFonts();
    behaveBegin();
    dispatchScripts('init');
    startEntitySounds();
    running = true;
    lastTime = performance.now();
    requestAnimationFrame(frame);
  }

  // A read-only look at the UI state (screens, focus, what is shown), for tests and tools.
  function inspect() {
    const top = screenTop();
    return {
      screen: top ? top.name : '', depth: screenStack.length,
      focus: navFocus >= 0 && entities[navFocus] ? entities[navFocus].name : '', focusShown: navShown,
      shown: entities.filter((e) => e && e.active && entIsUi(e) && entShown(e)).map((e) => e.name),
      values: entities.filter((e) => e && e.active && (uiName(e, 'slider') || uiName(e, 'toggle')))
        .map((e) => [e.name, e.uiValue, e.btnToggled]),
      selected: entities.filter((e) => e && e.active && (uiName(e, 'dropdown') || uiName(e, 'tabs')))
        .map((e) => [e.name, e.uiValue, optionList(e)[e.uiValue] || '']),
      dialog: (dialogTop() || {}).name || '', quickDialog: qd ? qd.title : '', dropdownOpen: ddOpen >= 0 ? entities[ddOpen].name : '',
      tooltip: tipSlot >= 0 && tipTime >= 0.5 && entities[tipSlot] ? tipText(entities[tipSlot]) : '',
      slots: entities.filter((e) => e && e.active && uiName(e, 'slot')).map((e) => [e.name, e.uiItem, e.uiItemCount]),
      holding: hold >= 0 && entities[hold] ? entities[hold].name : '',
      radialOpen: radialOpen >= 0 && entities[radialOpen] ? entities[radialOpen].name : ''
    };
  }

  global.EyescirePlayer = { start, VK, UI_CANVAS_W, UI_CANVAS_H, inspect, api };
})(typeof window !== 'undefined' ? window : globalThis);
