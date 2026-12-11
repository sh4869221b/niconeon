"""Add the same GL receipts and isolated runner to each pinned source tree."""
from pathlib import Path
import sys


def replace_once(text, anchor, replacement):
    if text.count(anchor) != 1:
        raise ValueError(f"expected one anchor: {anchor!r}")
    return text.replace(anchor, replacement, 1)


root = Path(sys.argv[1])
render = root / "src/danmaku/DanmakuRenderNodeItem.cpp"
text = '#include "draw_receipts.hpp"\n' + render.read_text(encoding="utf-8")
for singular, plural, entry, name, draw in (
    ("Instance", "Instances", "InstanceData", "instances", "glDrawArraysInstanced(GL_TRIANGLES, 0, 6, instances.size());"),
    ("Vertex", "Vertices", "Vertex", "vertices", "glDrawArrays(GL_TRIANGLES, 0, vertices.size());"),
):
    receipts = f"m_zeroQa{plural}"
    clear = f"        clearPage{singular}Buffers();\n\n        for (const DanmakuRenderInstance"
    text = replace_once(text, clear, f"""        clearPage{singular}Buffers();
        {receipts}.resize(m_atlasPages.size());
        for (auto &ids : {receipts})
            ids.clear();

        for (const DanmakuRenderInstance""")
    append = f"            QVector<{entry}> &{name} = m_page{plural}[record.pageIndex];"
    text = replace_once(text, append, f"""            const bool visible = instance.alpha > 0 && instance.x < m_itemSize.width() &&
                instance.x + record.logicalSize.width() > 0 && instance.y < m_itemSize.height() &&
                instance.y + record.logicalSize.height() > 0;
            if (visible)
                {receipts}[record.pageIndex].append(instance.commentId);
{append}""")
    text = replace_once(text, draw, draw + f"\n                        zeroFirstPlaybackDraw({receipts}[pageIndex]);")
    member = f"    QVector<QVector<{entry}>> m_page{plural};"
    text = replace_once(text, member, member + f"\n    QVector<QStringList> {receipts};")
render.write_text(text, encoding="utf-8")

player = root / "src/playback/MpvItem.cpp"
text = player.read_text(encoding="utf-8")
anchor = '    mpv_set_option_string(m_mpv, "vo", "libmpv");'
text = replace_once(text, anchor, '''    for (const auto *option : {"config", "load-scripts", "save-position-on-quit", "gpu-shader-cache", "icc-cache"}) {
        if (mpv_set_option_string(m_mpv, option, "no") < 0)
            qFatal("Could not isolate libmpv option: %s", option);
    }
    if (mpv_set_option_string(m_mpv, "pause", "yes") < 0)
        qFatal("Could not establish the initial paused playback fixture");
''' + anchor)
player.write_text(text, encoding="utf-8")

with (root / "CMakeLists.txt").open("a", encoding="utf-8") as cmake:
    cmake.write("""
target_include_directories(niconeon_render PRIVATE "${NICONEON_ZERO_QA}")
qt_add_executable(zero_first_playback_qa "${NICONEON_ZERO_QA}/main.cpp")
target_link_libraries(zero_first_playback_qa PRIVATE niconeon_services Qt6::Test)
set_target_properties(zero_first_playback_qa PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
""")
