/* Loads script modules, plays the splash screens, then starts the game */
(function () {
  function loadScript(src) {
    return new Promise(function (resolve, reject) {
      const s = document.createElement('script');
      s.src = src;
      s.onload = resolve;
      s.onerror = function () { console.warn('[web] script missing:', src); resolve(); };
      document.body.appendChild(s);
    });
  }

  function loadAll(list) {
    let chain = Promise.resolve();
    for (let i = 0; i < list.length; i++) {
      chain = chain.then(function () { return loadScript(list[i]); });
    }
    return chain;
  }

  function loadImage(src) {
    return new Promise(function (resolve) {
      if (!src) { resolve(null); return; }
      const img = new Image();
      img.onload = function () { resolve(img); };
      img.onerror = function () { console.warn('[web] splash image missing:', src); resolve(null); };
      img.src = src;
    });
  }

  function seconds(text, fallback, max) {
    const v = parseFloat(text);
    if (!isFinite(v)) return fallback;
    return Math.min(max, Math.max(0, v));
  }

  /* Same look and timing as the desktop player: a dark card, fade in,
     hold, fade out under a black veil; a click, tap or key skips ahead. */
  function playSplash(canvas, cfg) {
    const steps = [];
    if (cfg.brand) steps.push({ brand: true, src: cfg.logo, hold: 2.2, fade: 0.45 });
    const list = cfg.screens || [];
    for (let i = 0; i < list.length && i < 8; i++) {
      if (!list[i].image) continue;
      steps.push({ brand: false, src: list[i].image, name: list[i].image,
        hold: seconds(list[i].hold, 2, 20), fade: seconds(list[i].fade, 0.4, 5) });
    }
    if (!steps.length) return Promise.resolve();

    return Promise.all(steps.map(function (s) { return loadImage(s.src); })).then(function (imgs) {
      return new Promise(function (done) {
        const ctx = canvas.getContext('2d');
        const font = '"Segoe UI", system-ui, -apple-system, "Helvetica Neue", Arial, sans-serif';
        let index = 0, phase = 0, acc = 0, arm = 0.3, last = 0, skip = false;

        function onSkip() { if (cfg.keys && arm <= 0) skip = true; }
        window.addEventListener('keydown', onSkip);
        canvas.addEventListener('mousedown', onSkip);
        canvas.addEventListener('touchstart', onSkip, { passive: true });
        try { canvas.focus(); } catch (e) {}

        function finish() {
          window.removeEventListener('keydown', onSkip);
          canvas.removeEventListener('mousedown', onSkip);
          canvas.removeEventListener('touchstart', onSkip);
          done();
        }

        function stage(vw, vh) {
          const bg = ctx.createLinearGradient(0, 0, 0, vh);
          bg.addColorStop(0, 'rgb(18,22,34)');
          bg.addColorStop(1, 'rgb(8,9,14)');
          ctx.fillStyle = bg;
          ctx.fillRect(0, 0, vw, vh);
          const glow = Math.min(vw, vh) * 2 / 3;
          const cx = vw / 2, cy = vh / 2 - vh / 18;
          const light = ctx.createRadialGradient(cx, cy, 0, cx, cy, glow / 2);
          light.addColorStop(0, 'rgba(72,112,176,0.22)');
          light.addColorStop(1, 'rgba(18,22,34,0)');
          ctx.fillStyle = light;
          ctx.fillRect(cx - glow / 2, cy - glow / 2, glow, glow);
        }

        function roundRect(x, y, w, h, r) {
          ctx.beginPath();
          ctx.moveTo(x + r, y);
          ctx.arcTo(x + w, y, x + w, y + h, r);
          ctx.arcTo(x + w, y + h, x, y + h, r);
          ctx.arcTo(x, y + h, x, y, r);
          ctx.arcTo(x, y, x + w, y, r);
          ctx.closePath();
        }

        /* one line centred on cx, with a little space between letters */
        function tracked(cx, y, msg, gap) {
          let total = 0;
          for (let i = 0; i < msg.length; i++) {
            total += ctx.measureText(msg[i]).width;
            if (i + 1 < msg.length) total += msg[i] === ' ' ? gap * 3 : gap;
          }
          let x = cx - total / 2;
          for (let i = 0; i < msg.length; i++) {
            ctx.fillText(msg[i], x, y);
            x += ctx.measureText(msg[i]).width;
            if (i + 1 < msg.length) x += msg[i] === ' ' ? gap * 3 : gap;
          }
        }

        function brand(vw, vh, logoImg) {
          const side = Math.min(vw, vh);
          const px = Math.max(18, Math.min(56, Math.floor(side / 28)));
          ctx.font = px + 'px ' + font;
          ctx.textBaseline = 'top';
          const th = Math.round(px * 1.33);
          let logo = 0;
          if (logoImg) {
            const cap = Math.max(240, Math.min(640, logoImg.naturalWidth || 240));
            logo = Math.min(cap, Math.max(96, Math.floor(side / 4)));
          }
          const gap = Math.floor(px / 2), rule = 2;
          const top = Math.max(16, (vh - (th + gap + rule + gap + logo)) / 2);
          ctx.fillStyle = 'rgb(226,230,238)';
          tracked(vw / 2, top, 'Made with Eyescire Engine', Math.max(1, Math.floor(px / 14)));
          const rw = Math.max(48, Math.min(120, Math.floor(side / 10)));
          ctx.fillStyle = 'rgb(126,156,196)';
          ctx.fillRect(vw / 2 - rw / 2, top + th + gap, rw, rule);
          if (logoImg) {
            const lx = (vw - logo) / 2, ly = top + th + gap + rule + gap;
            ctx.fillStyle = 'rgba(0,0,0,0.35)';
            roundRect(lx + 8, ly + logo / 10, logo, logo, logo / 7);
            ctx.fill();
            ctx.drawImage(logoImg, lx, ly, logo, logo);
          }
        }

        function picture(vw, vh, img) {
          const mx = Math.max(36, Math.floor(vw / 8)), my = Math.max(36, Math.floor(vh / 7));
          const maxw = Math.max(8, vw - mx * 2), maxh = Math.max(8, vh - my * 2);
          const iw = Math.max(1, img.naturalWidth), ih = Math.max(1, img.naturalHeight);
          let w = maxw, h = maxw * ih / iw;
          if (h > maxh) { h = maxh; w = maxh * iw / ih; }
          const x = (vw - w) / 2, y = (vh - h) / 2, m = 14;
          ctx.fillStyle = 'rgba(0,0,0,0.43)';
          roundRect(x - m + 6, y - m + 10, w + m * 2, h + m * 2, 10);
          ctx.fill();
          ctx.fillStyle = 'rgb(46,54,70)';
          ctx.fillRect(x - 1, y - 1, w + 2, h + 2);
          ctx.drawImage(img, x, y, w, h);
        }

        function tick(now) {
          let dt = last ? (now - last) / 1000 : 0.016;
          last = now;
          dt = Math.min(0.05, Math.max(0, dt));
          acc += dt;
          if (arm > 0) arm -= dt;
          const st = steps[index];
          if (skip) {
            skip = false;
            index++; phase = 0; acc = 0;
          } else if (phase === 0 && acc >= st.fade) { phase = 1; acc = 0; }
          else if (phase === 1 && acc >= st.hold) { phase = 2; acc = 0; }
          else if (phase === 2 && acc >= st.fade) { index++; phase = 0; acc = 0; }
          if (index >= steps.length) { finish(); return; }

          const s = steps[index];
          let vis = 1;
          if (phase === 0) vis = s.fade <= 0 ? 1 : acc / s.fade;
          else if (phase === 2) vis = s.fade <= 0 ? 0 : 1 - acc / s.fade;
          vis = Math.min(1, Math.max(0, vis));

          const parent = canvas.parentElement || document.body;
          const vw = Math.max(8, parent.clientWidth | 0), vh = Math.max(8, parent.clientHeight | 0);
          const dpr = window.devicePixelRatio || 1;
          if (canvas.width !== Math.round(vw * dpr) || canvas.height !== Math.round(vh * dpr)) {
            canvas.width = Math.round(vw * dpr);
            canvas.height = Math.round(vh * dpr);
          }
          ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
          ctx.globalAlpha = 1;
          stage(vw, vh);
          const img = imgs[index];
          if (s.brand) brand(vw, vh, img);
          else if (img) picture(vw, vh, img);
          else {
            ctx.font = '22px ' + font;
            ctx.textBaseline = 'middle';
            ctx.textAlign = 'center';
            ctx.fillStyle = 'rgb(200,206,216)';
            ctx.fillText(s.name, vw / 2, vh / 2);
            ctx.textAlign = 'left';
          }
          if (vis < 1) {
            ctx.fillStyle = 'rgba(0,0,0,' + (1 - vis) + ')';
            ctx.fillRect(0, 0, vw, vh);
          }
          requestAnimationFrame(tick);
        }
        requestAnimationFrame(tick);
      });
    }).then(function () {
      const ctx = canvas.getContext('2d');
      ctx.setTransform(1, 0, 0, 1, 0, 0);
      ctx.textBaseline = 'alphabetic';
    });
  }

  const canvas = document.getElementById('game');
  const scene = window.EYESCIRE_SCENE || { entities: [] };
  const files = window.EYESCIRE_SCRIPT_FILES || ['scripts/player.js'];
  const splash = window.EYESCIRE_SPLASH || { brand: 1, keys: 1, logo: '', screens: [] };
  const title = scene.projectName || 'Game';
  document.title = title;

  Promise.all([loadAll(files), playSplash(canvas, splash)]).then(function () {
    EyescirePlayer.start({
      canvas: canvas,
      scene: scene,
      scripts: window.EYESCIRE_SCRIPTS || {},
      projectName: title
    });
  });
})();
