"""Patch only a disposable checkout of the verified main tree, never an existing build."""
from pathlib import Path
from subprocess import check_output
import shutil
import sys

target = Path(sys.argv[1]).resolve()
base = Path(__file__).resolve().parent
if (base.is_relative_to(target) or
        check_output(["git", "rev-parse", "HEAD"], cwd=target, text=True).strip() !=
        "3ccd6078887ee5771853a21e0f4d9b6298cd6d88" or
        check_output(["git", "status", "--porcelain"], cwd=target)):
    sys.exit("Requires a clean, separate 3ccd607 checkout")
for name in ('receipts.hpp', 'methods.inc', 'guard.inc', 'launch.hpp', 'fixed.cpp'):
    shutil.copyfile(base / name, target / 'src' / name)


def edit(name, *pairs):
    path = target / name
    text = path.read_text(encoding="utf-8")
    for before, after in pairs:
        if text.count(before) != 1:
            sys.exit(f"bad anchor {before} in {name}")
        text = text.replace(before, after)
    path.write_text(text, encoding="utf-8")


with (target / 'CMakeLists.txt').open('a') as output:
    output.write("""
qt_add_executable(main_atlas_fixed src/fixed.cpp)
target_link_libraries(main_atlas_fixed PRIVATE niconeon_render Qt6::GuiPrivate)
set_target_properties(main_atlas_fixed PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
""")

edit("src/app/main.cpp",
    ('#include <clocale>', '#include <clocale>\n#include "launch.hpp"'),
    ('int main(int argc, char *argv[]) {', '''int main(int argc, char *argv[]) {
    if (!qa::prepare()) return 2;'''),
    ('    QCoreApplication::setOrganizationName(QStringLiteral("sh4869221b"));',
     '    QCoreApplication::setOrganizationName(QStringLiteral("Niconeon-AtlasQA"));'),
    ('    options.fetch.cookie = qgetenv("NICONICO_COOKIE");\n    if (options.fetch.cookie.isEmpty())\n        options.fetch.cookie = qgetenv("NICONEON_NICONICO_COOKIE");',
     '''    QTemporaryDir profile;
    if(!profile.isValid()) return 2;
    qa::settingsPath=profile.filePath("settings.ini");
    {
        QSettings settings(profile.filePath("settings.ini"),QSettings::IniFormat);
        settings.setValue("ui/perfProfile","high");
        settings.setValue("ui/perfLogEnabled",true);
        settings.sync();
        if(settings.status()!=QSettings::NoError)return 2;
    }
    options.storePaths = niconeon::StorePaths{profile.filePath("data.db"),profile.filePath("comment-cache.db")};
    int result=1;
    {'''),
    ('    bool exitOk = false;', '''    if(!engine.rootObjects().isEmpty()){
        auto *window=qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        if(window) QObject::connect(window,&QQuickWindow::frameSwapped,window,[]{
            if(qa::render.swaps.size()<8192) qa::render.swaps.append(qa::now()); else qa::render.overflow=true;
        },Qt::DirectConnection);
    }
    bool exitOk = false;'''),
    ('    return loadFailed ? 1 : exitCode;', '''    result=loadFailed?1:exitCode;
    }
    if(!qa::save(qEnvironmentVariable("NICONEON_APP_PROFILE_OUTPUT"))) return 3;
    return result;'''))

edit("src/app/ApplicationController.cpp",
    ('#include <cmath>', '#include <cmath>\n#include "receipts.hpp"'),
    ('QObject(parent), m_service(std::move(options), this)', 'QObject(parent), m_settings(qa::settingsPath, QSettings::IniFormat), m_service(std::move(options), this)'),
    ('        m_totalComments = count;', '        m_totalComments = count;\n        qa::offered = int(count);'),
    ('        m_dropped += result.droppedComments;', '''        m_dropped += result.droppedComments;
        qa::dropped += int(result.droppedComments);
        qa::coalesced += int(result.coalescedComments);
        for(const auto &c:result.emitComments) qa::add(qa::emitted,c.commentId);'''),
    ('            m_dropped += result.emitComments.size();','''            m_dropped += result.emitComments.size();
            qa::queueDrop += int(result.emitComments.size());'''))
edit("src/danmaku/DanmakuController.cpp",
    ('#include "danmaku/DanmakuController.hpp"', '#include "danmaku/DanmakuController.hpp"\n#include "receipts.hpp"'),
    ('        appendedRows.push_back(row);','        appendedRows.push_back(row);\n        qa::add(qa::admitted,item.commentId); qa::admission(item.commentId,item.spriteId);'))
edit("src/danmaku/DanmakuTextSpriteCache.cpp",
    ('#include "danmaku/DanmakuTextSpriteCache.hpp"', '#include "danmaku/DanmakuTextSpriteCache.hpp"\n#include "receipts.hpp"'),
    ('        uploads.push_back(std::move(upload));', '        qa::bakedNow(upload.spriteId);\n        uploads.push_back(std::move(upload));'))
edit("src/danmaku/DanmakuRenderNodeItem.cpp",
    ('            ++m_perfSpriteUploadCount;', """            auto &seen=qa::render.received;
            if(!seen.contains(upload.spriteId)){
                if(seen.size()>=qa::maxIds)qa::render.overflow=true;
                else seen.insert(upload.spriteId,qa::now());
            }
            ++m_perfSpriteUploadCount;"""),
    ('#include <utility>','#include <utility>\n#include "receipts.hpp"'),
    ('        if (m_requestedBackend != backend) {','''        const auto began=qa::now();
        if (m_requestedBackend != backend) {'''),
    ('    }\n\n    RenderingFlags flags()', '''        m_sync=qa::now()-began;
        qaIndex();
    }

    RenderingFlags flags()'''),
    ('        // Qt 6 does not establish', '''        const auto began=qa::now();
        m_stats={}; m_issued.clear();
        const auto report=qScopeGuard([&]{finishReceipt(began);});
        // Qt 6 does not establish'''),
    ('        int drawCallsThisFrame = 0;', '''        int &drawCallsThisFrame=m_stats.draws;
#include "guard.inc"'''),
    ('!m_atlasInstancingUnsupported && supportsAtlasInstancing(ctx)', '!qa::vertices && !m_atlasInstancingUnsupported && supportsAtlasInstancing(ctx)'),
    ('                } else {\n                    m_atlasProgram->bind();', '''                } else if (qaNamedDraw(mvp,supported)) {
                    if (!m_stats.error) ++drawCallsThisFrame;
                } else {
                    m_atlasProgram->bind();'''),
    ('                    for (int pageIndex = 0; pageIndex < m_pageInstances.size(); ++pageIndex) {',
     '''                    if(qa::logical()) {
                        drawCallsThisFrame=qaRuns(m_pageInstances,m_instanceVbo,1,[&](int count){
                            glDrawArraysInstanced(GL_TRIANGLES,0,6,count);
                        });
                    } else for (int pageIndex = 0; pageIndex < m_pageInstances.size(); ++pageIndex) {'''),
    ('                        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, instances.size());',
     '''                        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, instances.size());
                        issued(int(instances.size()));'''),
    ('                    for (int pageIndex = 0; pageIndex < m_pageVertices.size(); ++pageIndex) {',
     '''                    if(qa::logical()) {
                        drawCallsThisFrame=qaRuns(m_pageVertices,m_frameVbo,6,[&](int count){
                            glDrawArrays(GL_TRIANGLES,0,count);
                        });
                    } else for (int pageIndex = 0; pageIndex < m_pageVertices.size(); ++pageIndex) {'''),
    ('                        glDrawArrays(GL_TRIANGLES, 0, vertices.size());',
     '''                        glDrawArrays(GL_TRIANGLES, 0, vertices.size());
                        issued(int(vertices.size()/6));'''),
    ('    bool ensureAtlasGlResources() {', '#include "methods.inc"\n    bool ensureAtlasGlResources() {'),
    ('    bool updateAtlasTextures() {','''    bool updateAtlasTextures() {
        const auto beganUpload=qa::now();
        auto countUpload=qScopeGuard([&]{m_stats.upload=qa::now()-beganUpload;});'''),
    ('            page.textureDirty = false;', '            ++m_stats.uploads;\n            page.textureDirty = false;'),
    ('m_atlasPages.size() < kMaxAtlasPages','m_atlasPages.size() < (qa::cap()==12?12:kMaxAtlasPages)'),
    ('    void releaseResources() {','''    void releaseResources() {
        m_named.reset();
        m_unitLimit=-1;
        m_declined=false;
        if(m_selectVbo.isCreated())m_selectVbo.destroy();'''))
