#pragma once

namespace hm::stitching {
// Alignment step of the standalone selector. The server owns the rectification
// and validates the same integer cell edges as the running reader.
inline constexpr char kScoreboardAlignmentPage[] = R"HTML(
<style>
#fitDialog{color:#eee;background:#202326;border:1px solid #777;max-width:92vw}
#fitDialog::backdrop{background:#000b}
#fitCanvas{position:static;display:block;width:min(80vw,1100px);height:auto;max-height:62vh;
  object-fit:fill;cursor:move;touch-action:none;background:#101214}
#fitDialog button:focus-visible{outline:2px solid #ffbf69}
</style>
<dialog id="fitDialog" aria-labelledby="fitTitle"><h2 id="fitTitle">Align scoreboard boxes for this game</h2>
<p>Drag the outline to move all boxes. Drag a handle to resize them together.</p>
<canvas id="fitCanvas" aria-label="Game scoreboard alignment"></canvas>
<button id="fitReset">↶ Reset to default</button><button id="fitBack">← Back to corners</button>
<button id="fitConfirm">✓ Use alignment and continue</button><div id="fitStatus" role="status"></div></dialog>
<script>
const fitDialog = document.getElementById('fitDialog');
const fitCanvas = document.getElementById('fitCanvas');
const fitStatus = document.getElementById('fitStatus');
const endpoint = path => path + '?token=' + encodeURIComponent(token);
let review, board, cells, original, target, gesture;
const clamp = (n, lo, hi) => Math.min(hi, Math.max(lo, n));
function fitPoint(e) {
  const r = fitCanvas.getBoundingClientRect();
  return [(e.clientX-r.left)*fitCanvas.width/r.width, (e.clientY-r.top)*fitCanvas.height/r.height];
}
function handles() {
  const [x,y,w,h] = target;
  return [[0,0],[.5,0],[1,0],[1,.5],[1,1],[.5,1],[0,1],[0,.5]].map(([u,v]) => [x+u*w,y+v*h,u,v]);
}
function handleSize() {
  const r = fitCanvas.getBoundingClientRect();
  return [fitCanvas.width/r.width*6, fitCanvas.height/r.height*6];
}
function drawFit() {
  const ctx = fitCanvas.getContext('2d');
  ctx.drawImage(board, 0, 0, fitCanvas.width, fitCanvas.height);
  const [x,y,w,h] = target, [ox,oy,ow,oh] = original;
  const [hx,hy] = handleSize();
  ctx.lineWidth = Math.max(hx,hy)/4;
  ctx.strokeStyle = '#69daed';
  for (const [l,t,cw,ch] of cells) {
    const left = Math.round((l-ox)*w/ow), top = Math.round((t-oy)*h/oh);
    ctx.strokeRect(x+left,y+top,Math.round((l+cw-ox)*w/ow)-left,Math.round((t+ch-oy)*h/oh)-top);
  }
  ctx.strokeStyle = ctx.fillStyle = '#ffbd68';
  ctx.strokeRect(x,y,w,h);
  for (const [l,t] of handles()) ctx.fillRect(l-hx/2,t-hy/2,hx,hy);
  document.getElementById('fitReset').disabled = original.every((v,i) => v===target[i]);
}
function hitHandle(x,y) {
  const [hx,hy] = handleSize();
  return handles().find(([l,t]) => Math.abs(x-l)<=hx && Math.abs(y-t)<=hy);
}
fitCanvas.onpointerdown = e => {
  if (e.button!==0) return;
  const [x,y] = fitPoint(e), handle = hitHandle(x,y);
  const [l,t,w,h] = target;
  if (!handle && (x<l || x>l+w || y<t || y>t+h)) return;
  gesture = {x,y,start:[...target],handle,id:e.pointerId};
  fitCanvas.setPointerCapture(e.pointerId);
};
fitCanvas.onpointermove = e => {
  const [x,y] = fitPoint(e);
  if (!gesture) {
    const h = hitHandle(x,y);
    fitCanvas.style.cursor = !h ? 'move' : h[2]===.5 ? 'ns-resize' : h[3]===.5 ? 'ew-resize'
        : h[2]===h[3] ? 'nwse-resize' : 'nesw-resize';
    return;
  }
  if (gesture.id!==e.pointerId) return;
  const dx = Math.round(x-gesture.x), dy = Math.round(y-gesture.y);
  const [l,t,w,h] = gesture.start, W = fitCanvas.width, H = fitCanvas.height;
  if (!gesture.handle) {
    target = [clamp(l+dx,0,W-w),clamp(t+dy,0,H-h),w,h];
  } else {
    const [,,u,v] = gesture.handle;
    const left = u===0 ? clamp(l+dx,0,l+w-1) : l, right = u===1 ? clamp(l+w+dx,left+1,W) : l+w;
    const top = v===0 ? clamp(t+dy,0,t+h-1) : t, bottom = v===1 ? clamp(t+h+dy,top+1,H) : t+h;
    target = [left,top,right-left,bottom-top];
  }
  drawFit();
};
fitCanvas.onlostpointercapture = () => { gesture = null; };
document.getElementById('fitReset').onclick = () => { target = [...original]; drawFit(); };
document.getElementById('fitBack').onclick = () => fitDialog.close();
document.getElementById('fitConfirm').onclick = async e => {
  e.target.disabled = true;
  const fit = original.every((v,i) => v===target[i]) ? {} : {layout:review.layout,bounds:target};
  try {
    if (await post('/save', JSON.stringify({points,alignment:fit}))) fitDialog.close();
    else fitStatus.textContent = document.getElementById('status').textContent;
  } catch (error) { fitStatus.textContent = error.message; }
  finally { if (fitDialog.open) e.target.disabled = false; }
};
document.getElementById('save').onclick = async e => {
  const button = e.currentTarget;
  button.disabled = true;
  try {
    const response = await fetch(endpoint('/alignment'));
    if (!response.ok) throw new Error(await response.text());
    review = await response.json();
    if (!review.alignment) {
      if (await post('/save',JSON.stringify({points}))) return;
    } else {
      const frame = await fetch(endpoint('/review-frame'), {method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({points})});
      if (!frame.ok) throw new Error(await frame.text());
      const url = URL.createObjectURL(await frame.blob());
      try { board = new Image(); board.src = url; await board.decode(); }
      finally { URL.revokeObjectURL(url); }
      cells = [];
      for (const field of Object.values(review.profile.fields))
        for (const format of Object.values(field))
          for (const role of ['digits','dots','dark_dots','blank_digits']) cells.push(...(format[role] || []));
      const l = Math.min(...cells.map(c=>c[0])), t = Math.min(...cells.map(c=>c[1]));
      original = [l,t,Math.max(...cells.map(c=>c[0]+c[2]))-l,Math.max(...cells.map(c=>c[1]+c[3]))-t];
      target = [...review.alignment.bounds];
      [fitCanvas.width, fitCanvas.height] = review.profile.size;
      fitCanvas.style.width = 'min(80vw, 1100px, ' + (62*fitCanvas.width/fitCanvas.height) + 'vh)';
      fitStatus.textContent = '';
      fitDialog.showModal();
      drawFit();
    }
  } catch (error) { document.getElementById('status').textContent = error.message; }
  button.disabled = false;
};
</script>)HTML";
} // namespace hm::stitching
