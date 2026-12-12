"""Reuse the exact pages8 observer on two clean, detached copies. No simulated clock."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import shutil

qa, scratch = map(lambda p: Path(p).resolve(),sys.argv[1:3])
arm = sys.argv[3]
assert arm in ("gui","worker")
root = Path(__file__).resolve().parent
for folder, ref in [(qa,"SAMPLER"),(scratch,"PREVIOUS" if arm=="worker" else "BASELINE")]:
    def git(*args):
        return subprocess.check_output(["git",*args],cwd=folder,text=True).strip()
    if (git("rev-parse","HEAD")!=os.environ[ref] or git("rev-parse","HEAD^{tree}")!=os.environ[ref+"_TREE"]
            or git("branch","--show-current") or git("status","--porcelain")):
        sys.exit("requires pinned detached clean inputs")

with tempfile.TemporaryDirectory() as tmp:
    copy = Path(tmp)/"observer"
    shutil.copytree(qa/"tests/qa/main-sampler",copy)
    script = copy/"apply.py"
    text = script.read_text(encoding="utf8").replace("3ccd6078887ee5771853a21e0f4d9b6298cd6d88",git("rev-parse","HEAD"))
    # Add our own paint instrumentation to the appropriate GUI or worker path.
    text = text[:text.index('edit("src/danmaku/DanmakuTextSpriteCache.cpp"')] + text[text.index('edit("src/danmaku/DanmakuRenderNodeItem.cpp"'):]
    script.write_text(text,encoding="utf8")
    subprocess.run([sys.executable,"-B",script,scratch],check=True)

def edit(name,old,new):
    path=scratch/"src"/name
    text=path.read_text(encoding="utf8")
    if text.count(old)!=1: raise ValueError(name+" anchor: "+old)
    path.write_bytes(text.replace(old,new).encode())

shutil.copyfile(root.parent/"exit-replay/timing.hpp",scratch/"src/timing.hpp")
edit("launch.hpp","if (!QStringList",f'''if (qEnvironmentVariable("NICONEON_QA_RASTER") != "{arm}" || mode != "pages8" || !QStringList''')
edit("launch.hpp","rate != 40 && rate != 400","rate != 40 && rate != 100 && rate != 200 && rate != 400")
edit("launch.hpp","start = now();","stats::gui=QThread::currentThread(); start = now();")
edit("receipts.hpp","#pragma once",'#pragma once\n#include "timing.hpp"')
edit("receipts.hpp","inline QHash<quint32, qint64> baked;",'''// Single writer per array. Only read after controller destruction and worker join.
inline std::array<qint64, maxIds+1> begins{}, finalReady{}, guiReady{};
inline std::array<int, maxIds+1> paints{};
inline void finishImage(quint32 id, qint64 begin){
    if(!id || id>maxIds) qFatal("synthetic ID out of range");
    if(!paints[id]++) begins[id]=begin;
    finalReady[id]=now();
}
inline QHash<quint32, qint64> baked;''')
edit("receipts.hpp","QJsonArray rows, ids, swaps;",'''QJsonArray rows, ids, swaps, paintsById;''')
edit("receipts.hpp","        ids.append(",'''        const auto s=sprites[i];
        if(s>maxIds) return false;
        paintsById.append(QJsonArray{relative(begins[s]),relative(finalReady[s]),relative(guiReady[s]),paints[s]});
        ids.append(''')
edit("receipts.hpp",'const QJsonObject data{{"mode", mode},','''const QJsonObject data{{"mode", mode},{"raster",qEnvironmentVariable("NICONEON_QA_RASTER")},
                          {"timing",stats::report()},{"paints",paintsById},''')
controller="danmaku/DanmakuController.cpp"
cache="danmaku/DanmakuTextSpriteCache.cpp"
worker="danmaku/DanmakuRasterWorker.cpp"
key="bool DanmakuController::rasterizePendingSpritesWithinBudget() {"
edit(controller,key,key+" stats::Span elapsed{stats::schedule};")
unit=worker if arm=="worker" else cache
edit(unit,"#include <utility>",'#include <utility>\n#include "receipts.hpp"')
if arm=="worker":
    edit(worker,"m_work.emplace(","stats::submitted=stats::now(); m_work.emplace(")
    edit(worker,"work = std::move(*m_work);","stats::queue.add(stats::submitted); work = std::move(*m_work);")
    edit(worker,"m_resultAvailable.store(true,","stats::published=stats::now(); m_resultAvailable.store(true,")
    edit(worker,"Q_ASSERT(m_busy && m_result);","stats::adopt.add(stats::published); Q_ASSERT(m_busy && m_result);")
    key="result.uploads.append(DanmakuTextSpriteCache::paint(recipe));"
    edit(worker,key,'''if(QThread::currentThread()==stats::gui) qFatal("paint on GUI");
            const auto began=qa::now();
            '''+key+'''
            stats::workerPaint.add(began);
            if(!result.uploads.back().image.isNull()) qa::finishImage(recipe.id,began);''')
    edit(controller,"    m_paintingSpriteIds.clear();","    stats::Span claim{stats::claim}; m_paintingSpriteIds.clear();")
    key="    for (auto &upload : result->uploads)"
    edit(controller,key,'''    for (const auto &u: std::as_const(result->uploads)) {
        qa::bakedNow(u.spriteId); qa::guiReady.at(u.spriteId)=qa::now();
    }
'''+key)
else:
    key="auto upload = bakeSprite(id, *raster, pixelSize, dpr);"
    edit(cache,key,'''if(QThread::currentThread()!=stats::gui) qFatal("baseline thread");
        const auto began=qa::now();
        '''+key+'''
        stats::guiPaint.add(began);''')
    key="        uploads.push_back(std::move(upload));"
    edit(cache,key,'''        qa::finishImage(id,began); qa::bakedNow(id); qa::guiReady.at(id)=qa::now();
'''+key)
