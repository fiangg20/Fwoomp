#pragma once

inline constexpr const char* kPage = R"PAGE(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Fwoomp</title>
<style>
*{box-sizing:border-box}
body{margin:0;padding:20px 16px 40px;font:16px/1.4 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif;background:#0e1116;color:#e9ecf3}
main{max-width:560px;margin:0 auto}
h1{font-size:24px;margin:8px 0 4px}
.sub{color:#8d96a8;margin:0 0 20px;font-size:14px}
h2{font-size:12px;letter-spacing:.08em;text-transform:uppercase;color:#8d96a8;margin:28px 0 10px}
.drop{display:block;border:2px dashed #34405a;border-radius:18px;padding:30px 16px;text-align:center;background:#151a23;cursor:pointer}
.drop.over{border-color:#4cc2ff;background:#16212e}
.drop b{display:block;font-size:18px;margin-bottom:4px}
.drop span{color:#8d96a8;font-size:14px}
input[type=file]{display:none}
.row{background:#151a23;border:1px solid #232b3a;border-radius:14px;padding:12px 14px;margin-bottom:8px}
a.row{display:block;color:inherit;text-decoration:none}
.top{display:flex;justify-content:space-between;align-items:center;gap:12px}
.name{overflow:hidden;text-overflow:ellipsis;white-space:nowrap;min-width:0}
.meta{color:#8d96a8;font-size:13px;white-space:nowrap}
.bar{height:6px;border-radius:3px;background:#232b3a;margin-top:10px;overflow:hidden}
.bar i{display:block;height:100%;width:0;background:linear-gradient(90deg,#4cc2ff,#6d7cff)}
.bar i.ok{background:#3ccf91}
.bar i.bad{background:#ff6b6b}
.empty{color:#8d96a8;font-size:14px;padding:6px 2px}
</style></head><body><main>
<h1>Fwoomp</h1>
<p class="sub" id="state">Connected to your PC</p>
<h2>Send to PC</h2>
<label class="drop" id="drop"><input type="file" id="pick" multiple><b>Tap to choose files</b><span>Photos, videos, documents, anything</span></label>
<div id="uploads" style="margin-top:12px"></div>
<h2>From PC</h2>
<div id="files"><div class="empty">Nothing shared yet. Add files on your PC.</div></div>
</main>
<script>
(function(){
var K=new URLSearchParams(location.search).get('k')||'';
var $=function(i){return document.getElementById(i)};
function fmt(n){var u=['B','KB','MB','GB','TB'],i=0;while(n>=1024&&i<4){n/=1024;i++}return (i?n.toFixed(1):n)+' '+u[i]}
function el(tag,cls,text){var e=document.createElement(tag);if(cls)e.className=cls;if(text!==undefined)e.textContent=text;return e}
var queue=[],running=false;
function enqueue(list){for(var i=0;i<list.length;i++)queue.push(list[i]);if(!running)next()}
function next(){var f=queue.shift();if(!f){running=false;return}running=true;upload(f,next)}
function upload(file,done){
var row=el('div','row'),top=el('div','top'),name=el('div','name',file.name),meta=el('div','meta','0%'),bar=el('div','bar'),fill=el('i');
top.appendChild(name);top.appendChild(meta);bar.appendChild(fill);row.appendChild(top);row.appendChild(bar);
$('uploads').insertBefore(row,$('uploads').firstChild);
var x=new XMLHttpRequest();
x.open('POST','/up?k='+encodeURIComponent(K)+'&n='+encodeURIComponent(file.name));
x.upload.onprogress=function(e){if(e.lengthComputable){var p=Math.round(e.loaded/e.total*100);fill.style.width=p+'%';meta.textContent=p+'%'}};
x.onload=function(){fill.style.width='100%';if(x.status===200){fill.className='ok';meta.textContent='Done - '+fmt(file.size)}else{fill.className='bad';meta.textContent='Failed'}done()};
x.onerror=function(){fill.style.width='100%';fill.className='bad';meta.textContent='Failed';done()};
x.send(file)}
$('pick').onchange=function(e){var files=Array.prototype.slice.call(e.target.files);e.target.value='';enqueue(files)};
var d=$('drop');
['dragenter','dragover'].forEach(function(t){d.addEventListener(t,function(e){e.preventDefault();d.classList.add('over')})});
['dragleave','drop'].forEach(function(t){d.addEventListener(t,function(e){e.preventDefault();d.classList.remove('over')})});
d.addEventListener('drop',function(e){enqueue(Array.prototype.slice.call(e.dataTransfer.files))});
var last='';
function refresh(){
fetch('/api/list?k='+encodeURIComponent(K),{cache:'no-store'}).then(function(r){if(!r.ok)throw 0;return r.json()}).then(function(items){
$('state').textContent='Connected to your PC';
var sig=JSON.stringify(items);if(sig===last)return;last=sig;
var box=$('files');box.textContent='';
if(!items.length){box.appendChild(el('div','empty','Nothing shared yet. Add files on your PC.'));return}
items.forEach(function(it){
var a=el('a','row');a.href='/dl/'+it.id+'?k='+encodeURIComponent(K);a.setAttribute('download',it.name);
var top=el('div','top');top.appendChild(el('div','name',it.name));top.appendChild(el('div','meta',fmt(it.size)+'  \u2193'));
a.appendChild(top);box.appendChild(a)})
}).catch(function(){$('state').textContent='PC not reachable. Is Fwoomp still open?'})}
refresh();setInterval(refresh,3000);
})();
</script></body></html>
)PAGE";
