"""Apply narrow, identical trace hooks in independently checked-out QA arms."""
from pathlib import Path
import sys


def once(text, original, replacement):
    if text.count(original) != 1:
        raise ValueError(f"Expected one source anchor: {original!r}")
    return text.replace(original, replacement, 1)


def source(root, name, patches):
    path = root / "src" / name
    text = '#include "startup_qa_trace.hpp"\n' + path.read_text(encoding="utf-8")
    for original, replacement in patches:
        text = once(text, original, replacement)
    path.write_text(text, encoding="utf-8")


def main():
    root = Path(sys.argv[1])
    candidate = sys.argv[2] == "candidate"
    source(root, "playback/MpvItem.cpp", [
        ('    mpv_set_option_string(m_mpv, "vo", "libmpv");', '''
    for (const auto *name : {"config", "load-scripts", "save-position-on-quit", "gpu-shader-cache", "icc-cache"}) {
        if (mpv_set_option_string(m_mpv, name, "no") < 0) {
            startupqa::mpvOptionsError();
            mpv_terminate_destroy(m_mpv);
            m_mpv = nullptr;
            m_state->handle = nullptr;
            return;
        }
    }
    mpv_set_option_string(m_mpv, "vo", "libmpv");'''),
        ('        mpv_render_context_render(m_state->renderContext, parameters);', '''
        mpv_render_frame_info info{};
        mpv_render_param nextInfo{MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info};
        const auto begin = startupqa::nowUs();
        const int infoResult = mpv_render_context_get_info(m_state->renderContext, nextInfo);
        const int renderResult = mpv_render_context_render(m_state->renderContext, parameters);
        startupqa::video(begin, startupqa::nowUs(), infoResult >= 0 ? info.flags : 0, renderResult,
                         QOpenGLContext::currentContext());'''),
        ('        const qint64 newPos = static_cast<qint64>(posSec * 1000.0);', '''
        double deviation = 0;
        int64_t audio = 0;
        const bool audioPresent = mpv_get_property(m_mpv, "audio-out-params/samplerate", MPV_FORMAT_INT64,
                                                   &audio) >= 0;
        const bool syncValid = mpv_get_property(m_mpv, "avsync", MPV_FORMAT_DOUBLE, &deviation) >= 0 &&
                               std::isfinite(deviation);
        startupqa::av(posSec, audioPresent, syncValid, deviation);
        const qint64 newPos = static_cast<qint64>(posSec * 1000.0);'''),
    ])
    overlay = [
        ('        for (const DanmakuSpriteUpload &upload : uploads) {', '''
        startupqa::cpuHandoff(uploads);
        for (const DanmakuSpriteUpload &upload : uploads) {'''),
        ('        m_perfDrawCalls += drawCallsThisFrame;', '''
        if (drawCallsThisFrame > 0 && backendForRender == DanmakuRendererBackend::FrameImage) {
            startupqa::fallback();
        }
        m_perfDrawCalls += drawCallsThisFrame;'''),
    ]
    for buffer, entry, ids in (("Instance", "InstanceData", "instances"), ("Vertex", "Vertex", "vertices")):
        plural = {"Instance": "Instances", "Vertex": "Vertices"}[buffer]
        qa = f"m_qa{buffer}Ids"
        draw = ("glDrawArraysInstanced(GL_TRIANGLES, 0, 6, instances.size());" if buffer == "Instance"
                else "glDrawArrays(GL_TRIANGLES, 0, vertices.size());")
        divisor = "" if buffer == "Instance" else " / 6"
        overlay.extend([
            (f"        clearPage{buffer}Buffers();\n\n        for (const DanmakuRenderInstance",
             f"        clearPage{buffer}Buffers();\n        {qa} = QVector<QStringList>(m_atlasPages.size());"
             "\n\n        for (const DanmakuRenderInstance"),
            (f"            QVector<{entry}> &{ids} = m_page{plural}[record.pageIndex];", f'''
            const bool intersects = instance.alpha > 0 && instance.x < m_itemSize.width() &&
                instance.x + record.logicalSize.width() > 0 && instance.y < m_itemSize.height() &&
                instance.y + record.logicalSize.height() > 0;
            {qa}[record.pageIndex].append(intersects ? instance.commentId : QString{{}});
            QVector<{entry}> &{ids} = m_page{plural}[record.pageIndex];'''),
            (draw, draw + f"\n                        startupqa::quads({qa}.value(pageIndex), {ids}.size(){divisor});"),
            (f"    QVector<QVector<{entry}>> m_page{plural};",
             f"    QVector<QVector<{entry}>> m_page{plural};\n    QVector<QStringList> {qa};"),
        ])
    if candidate:
        overlay.append(
            ('            if (isVisible() && m_controller && m_controller->collectReadySpriteRaster())',
             '''            if (!startupqa::preparationOwnsResult() && isVisible() && m_controller &&
                m_controller->collectReadySpriteRaster())'''))
    source(root, "danmaku/DanmakuRenderNodeItem.cpp", overlay)
    if candidate:
        source(root, "danmaku/DanmakuTextSpriteCache.cpp", [
            ('    QImage image(recipe.pixelSize, QImage::Format_RGBA8888_Premultiplied);',
             '    const auto qaBegin = startupqa::nowUs();\n    QImage image(recipe.pixelSize, QImage::Format_RGBA8888_Premultiplied);'),
            ('    return {recipe.id, recipe.logicalSize, std::move(image)};',
             '    startupqa::paint(recipe.id, image.sizeInBytes(), qaBegin);\n    return {recipe.id, recipe.logicalSize, std::move(image)};'),
        ])
    else:
        source(root, "danmaku/DanmakuTextSpriteCache.cpp", [
            ('    return {id, QSize(raster.widthEstimate, DanmakuRenderStyle::kItemHeightPx),\n'
             '            rasterizeSprite(key.text, key.fontPixelSize, raster.widthEstimate, pixelSize, dpr)};',
             '''    const auto qaBegin = startupqa::nowUs();
    auto image = rasterizeSprite(key.text, key.fontPixelSize, raster.widthEstimate, pixelSize, dpr);
    startupqa::paint(id, image.sizeInBytes(), qaBegin);
    return {id, QSize(raster.widthEstimate, DanmakuRenderStyle::kItemHeightPx), std::move(image)};'''),
        ])


if __name__ == "__main__":
    main()
