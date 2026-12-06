/* ===== Tien ich dung chung cho cac bai hoc ===== */

/* Danh dau muc dang doc trong muc luc ben trai */
function initTocSpy() {
  const links = [...document.querySelectorAll('.sidebar nav a[href^="#"]')];
  const targets = links.map(a => document.querySelector(a.getAttribute('href'))).filter(Boolean);
  const onScroll = () => {
    let current = targets[0];
    for (const t of targets) if (t.getBoundingClientRect().top < 140) current = t;
    links.forEach(a => a.classList.toggle('active', current && a.getAttribute('href') === '#' + current.id));
  };
  document.addEventListener('scroll', onScroll, { passive: true });
  onScroll();
}

/* Luu tien do bai tap (checkbox) vao localStorage theo tung bai */
function initProgress(lessonId) {
  const boxes = [...document.querySelectorAll('.check input[type=checkbox]')];
  const key = 'eth-lesson-' + lessonId;
  const saved = JSON.parse(localStorage.getItem(key) || '{}');
  const bar = document.querySelector('#progress-bar');
  const label = document.querySelector('#progress-label');
  const update = () => {
    const done = boxes.filter(b => b.checked).length;
    const pct = boxes.length ? Math.round(done * 100 / boxes.length) : 0;
    if (bar) bar.style.width = pct + '%';
    if (label) label.textContent = `${done}/${boxes.length} mục đã xong`;
    localStorage.setItem(key, JSON.stringify(Object.fromEntries(boxes.map(b => [b.id, b.checked]))));
    localStorage.setItem(key + '-pct', String(pct));
  };
  boxes.forEach(b => { b.checked = !!saved[b.id]; b.addEventListener('change', update); });
  update();
}

/* Doi so sang chuoi hex co do dai co dinh */
const hex = (v, w = 4) => '0x' + (v >>> 0).toString(16).toUpperCase().padStart(w, '0');
const bin = (v, w) => (v >>> 0).toString(2).padStart(w, '0');
const sleep = ms => new Promise(r => setTimeout(r, ms));

/* Tao phan tu SVG nhanh */
function svgEl(tag, attrs = {}, text) {
  const el = document.createElementNS('http://www.w3.org/2000/svg', tag);
  for (const [k, v] of Object.entries(attrs)) el.setAttribute(k, v);
  if (text !== undefined) el.textContent = text;
  return el;
}

/* Trac nghiem: Q = [[cau hoi, [lua chon...], chi so dung, giai thich], ...] */
function initQuiz(sel, Q) {
  const root = document.querySelector(sel);
  Q.forEach(([q, opts, ans, why], qi) => {
    const div = document.createElement('div'); div.className = 'q';
    div.innerHTML = `<b>${qi + 1}. ${q}</b><div class="opts"></div><div class="why">${why}</div>`;
    opts.forEach((o, oi) => {
      const b = document.createElement('button'); b.textContent = o;
      b.onclick = () => {
        div.querySelectorAll('button').forEach((x, xi) => { x.classList.remove('right', 'wrong'); if (xi === ans) x.classList.add('right'); });
        if (oi !== ans) b.classList.add('wrong');
        div.querySelector('.why').style.display = 'block';
      };
      div.querySelector('.opts').appendChild(b);
    });
    root.appendChild(div);
  });
}
