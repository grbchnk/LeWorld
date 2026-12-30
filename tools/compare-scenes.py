"""Bundle original game screenshots in a local, offline before/after viewer."""
import base64
import json
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
folder = root / 'results' / 'visual'
pairs = [
    ('Панорама', 'oldridge', 'newridge', 'Сравните цвет стен под зелёными склонами и на дальних скалах.'),
    ('Гладкие плитки', '../win-x64/crown', 'crown', 'Посмотрите на жёлтую плитку справа внизу и зелёные плитки у основания кроны.'),
    ('Обрыв', 'oldhills', 'newhills', 'На левом обрыве теперь видны каменные ряды под слоем травы.'),
    ('Швы', 'newbare', 'newhills', 'Одна сборка с выключенными и включёнными швами. В игре их переключает G.'),
]

output = 'LeWorld-Compare.html'
if '--interaction' in sys.argv:
    folder = root / 'results' / 'stage'
    output = 'LeWorld-Interaction.html'
    pairs = [
        ('Горизонт', 'old4', 'range3072', 'Слева прежняя панорама на 832 шипа, справа дальность 3072. Ближние настройки одинаковы.'),
        ('Пластик', 'old2', 'new2', 'Сравните кромки, основание шипов и боковые грани салатовых деталей справа.'),
        ('Вода', 'old8', 'new8', 'Прозрачность теперь зависит от пути луча в воде. Посмотрите на берег в правой части кадра.'),
        ('Детализация', 'range3072', 'max', 'Дальность в обоих кадрах 3072. Сравните цену повышения детализации в отчёте.'),
    ]

def png(name):
    data = (folder / (name + '.png')).read_bytes()
    return 'data:image/png;base64,' + base64.b64encode(data).decode('ascii')

data = {name: png(name) for name in sorted({p[i] for p in pairs for i in (1, 2)})}
html = """<!doctype html>
<html lang="ru"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>LeWorld · Сравнение кадров</title>
<style>
*{box-sizing:border-box}body{margin:0;background:#101b22;color:#eaf4f5;font:16px/1.5 system-ui,sans-serif}
main{width:min(1280px,96vw);margin:2vh auto}header,nav,footer{display:flex;align-items:center;gap:8px;flex-wrap:wrap}
header,footer{justify-content:space-between}h1{font-size:clamp(20px,3vw,30px);margin:8px 0}
h1 small{color:#aec8d2;font-size:65%;font-weight:500}button{color:inherit;font:inherit;border:1px solid #44616f;border-radius:8px;background:transparent;padding:5px 12px;cursor:pointer}
button[aria-pressed=true]{color:#10242e;background:#74e9cf;border-color:#74e9cf}p{margin:8px 0 14px;color:#c5dce1}
figure{margin:0;position:relative;aspect-ratio:16/9;isolation:isolate;overflow:hidden;border-radius:9px;--x:50%}
img,input{position:absolute;width:100%;height:100%;inset:0;user-select:none}#before{clip-path:inset(0 calc(100% - var(--x)) 0 0)}
input{cursor:ew-resize;opacity:0;margin:0;touch-action:pan-y}figure:focus-within{outline:2px solid #74e9cf;outline-offset:3px}
#divider{position:absolute;left:var(--x);height:100%;width:2px;box-shadow:0 0 9px #10242e;background:white}
#divider:after{content:"↔";position:absolute;top:50%;transform:translate(-50%,-50%);background:#10242e;border:2px solid white;color:white;width:38px;text-align:center;border-radius:100%;font-size:24px}
footer{padding:10px 0;color:#a8c9d1;font-size:14px}b{font-size:16px;color:#fff}
</style>
<main><header><h1>LeWorld <small>мир 742</small></h1><nav aria-label="Ракурс"></nav></header>
<p id="note"></p>
<figure><img id="after" alt="Новый кадр"><img id="before" alt="Исходный кадр"><div id="divider"></div>
<input type="range" min="0" max="100" step="0.1" value="50" aria-label="Положение границы сравнения"></figure>
<footer><b id="a"></b><span>Перетащите границу или используйте стрелки ← →</span><b id="b"></b></footer></main>
<script>
const frames=%%FRAMES%%, scenes=%%PAIRS%%, el=q=>document.querySelector(q);
const slide=el('input');slide.oninput=()=>el('figure').style.setProperty('--x',slide.value+'%');
scenes.forEach(([title,left,right,note],i)=>{
 const btn=document.createElement('button');btn.textContent=title;el('nav').append(btn);
 btn.onclick=()=>{
  document.querySelectorAll('button').forEach(b=>b.setAttribute('aria-pressed',String(b===btn)));
  el('#before').src=frames[left];el('#after').src=frames[right];el('#note').textContent=note;
  el('#a').textContent=i===3?'Выключены':'До';el('#b').textContent=i===3?'Включены':'После';
  slide.value=50;slide.oninput();
 };
 if(!i)btn.click();
});
</script></html>"""
if '--interaction' in sys.argv:
    html = html.replace('Выключены', 'Стандартная').replace('Включены', 'Максимальная')
(root / output).write_text(html.replace('%%FRAMES%%', json.dumps(data))
    .replace('%%PAIRS%%', json.dumps(pairs, ensure_ascii=False)), encoding='utf-8')
