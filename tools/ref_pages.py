# -*- coding: utf-8 -*-
"""Render the 15 static reference pages (ref460/pages/pNN.html) and dump their DOM layout.

Each page is forced to show its 460x460 board unscaled at the origin, then:
  * ref460/pages/pNN.png        full-colour reference render
  * ref460/pages/pNN.json       every element box + computed style + text
  * ref460/pages/pNN_notext.png same page with text hidden (background chrome)
"""
import json
import os
import re
import subprocess
import sys
import tempfile

ROOT = r"G:\sgl界面\ref460\pages"
CHROME = r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe"
PROFILE_ROOT = os.path.join(tempfile.gettempdir(), "sglpages")

FIX = r"""
<style>
html,body{margin:0!important;padding:0!important;background:#000!important;
  display:block!important;overflow:hidden!important;gap:0!important}
#w{position:absolute!important;left:0!important;top:0!important;
   width:460px!important;height:460px!important;margin:0!important}
#s{transform:none!important;position:absolute!important;left:0!important;top:0!important}
</style>
"""

PROBE = r"""
<script>
(function(){
  var tries=0;
  function attempt(){
    if(++tries>200) return;
    var s=document.querySelector('#s');
    if(s && s.offsetWidth>=400){ run(s); return; }
    setTimeout(attempt,50);
  }
  function own(el){
    var t='';
    for(var i=0;i<el.childNodes.length;i++){var n=el.childNodes[i]; if(n.nodeType===3)t+=n.nodeValue;}
    return t.replace(/\s+/g,' ').trim();
  }
  function run(s){
    var base=s.getBoundingClientRect();
    var out=[],all=s.querySelectorAll('*');
    for(var i=0;i<all.length;i++){
      var el=all[i],r=el.getBoundingClientRect(),cs=getComputedStyle(el);
      out.push({
        tag:el.tagName.toLowerCase(), cls:(el.className||'')+'', id:el.id||'',
        text:own(el), full:(el.textContent||'').replace(/\s+/g,' ').trim(),
        x:Math.round((r.left-base.left)*10)/10, y:Math.round((r.top-base.top)*10)/10,
        w:Math.round(r.width*10)/10, h:Math.round(r.height*10)/10,
        color:cs.color, bg:cs.backgroundColor, bgi:cs.backgroundImage.slice(0,120),
        font:cs.fontSize+'/'+cs.fontWeight+' '+cs.fontFamily.split(',')[0],
        ls:cs.letterSpacing, lh:cs.lineHeight, align:cs.textAlign,
        opacity:cs.opacity, radius:cs.borderRadius,
        border:cs.borderTopWidth+' '+cs.borderTopStyle+' '+cs.borderTopColor,
        shadow:cs.boxShadow.slice(0,100), textShadow:cs.textShadow.slice(0,100),
        display:cs.display, overflow:cs.overflow, z:cs.zIndex
      });
    }
    var p=document.createElement('pre'); p.id='SGL_LAYOUT_JSON';
    p.textContent=JSON.stringify({board:{w:base.width,h:base.height},els:out});
    document.body.appendChild(p);
    var h=document.createElement('style');
    h.textContent='.a,.r,.mi,.hd,.sb,.cv,.sc{color:transparent!important}'+
      'body{--notext:1}';
    // hide pure-text leaves only
    for(var i=0;i<all.length;i++){
      var e=all[i];
      if(e.children.length===0 && own(e).length>0 && !/^(svg|path|i)$/.test(e.tagName.toLowerCase()))
        e.style.visibility='hidden';
    }
    document.head.appendChild(h);
  }
  attempt();
})();
</script>
"""


def build(src, dst):
    html = open(src, "r", encoding="utf-8", errors="replace").read()
    html = html.replace("</head>", FIX + PROBE + "</head>", 1)
    open(dst, "w", encoding="utf-8", errors="replace").write(html)


def chrome(args):
    subprocess.run([CHROME] + args, check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def process(name):
    src = os.path.join(ROOT, name + ".html")
    if not os.path.exists(src):
        return
    probe = os.path.join(tempfile.gettempdir(), "pg_" + name + ".html")
    build(src, probe)
    prof = os.path.join(PROFILE_ROOT, name)
    png = os.path.join(ROOT, name + ".png")
    note = os.path.join(ROOT, name + "_notext.png")
    dump = os.path.join(tempfile.gettempdir(), "pg_" + name + ".dom.html")
    url = "file:///" + probe.replace("\\", "/")
    common = ["--headless=new", "--disable-gpu", "--hide-scrollbars",
              "--force-device-scale-factor=1", "--window-size=460,460",
              "--virtual-time-budget=6000", url]
    chrome(["--user-data-dir=" + prof] + common + ["--screenshot=" + png])
    with open(dump, "w", encoding="utf-8", errors="replace") as f:
        subprocess.run([CHROME, "--headless=new", "--disable-gpu",
                        "--hide-scrollbars", "--force-device-scale-factor=1",
                        "--window-size=460,460", "--user-data-dir=" + prof + "d",
                        "--dump-dom", "--virtual-time-budget=6000", url],
                       stdout=f, stderr=subprocess.DEVNULL, check=False)
    html = open(dump, "r", encoding="utf-8", errors="replace").read()
    m = re.search(r'<pre id="SGL_LAYOUT_JSON">(.*?)</pre>', html, re.S)
    if not m:
        print("  !! no layout json for", name)
        return
    data = json.loads(m.group(1).replace("&quot;", '"').replace("&amp;", "&")
                      .replace("&lt;", "<").replace("&gt;", ">"))
    json.dump(data, open(os.path.join(ROOT, name + ".json"), "w", encoding="utf-8"),
              ensure_ascii=False, indent=1)
    # second screenshot with hidden text
    chrome(["--user-data-dir=" + prof + "n"] + common + ["--screenshot=" + note])
    texts = [e for e in data["els"] if e["text"]]
    print("  %-4s els=%3d texts=%2d" % (name, len(data["els"]), len(texts)))


if __name__ == "__main__":
    names = sys.argv[1:] or ["p%02d" % i for i in range(1, 16)]
    for n in names:
        print("page", n)
        process(n)
