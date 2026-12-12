// Candidate alone. No reservation until the service and GUI have accepted
// the actual batch. Do not overwrite a reservation, even a completed one.
int DanmakuController::prepareConfirmed(const QVariantList &batch) {
    if (batch.isEmpty() || batch.size()>kSpriteRasterBudgetPerFrame)
        return -1;
    if (m_previewBusy || !m_previewTexts.isEmpty() || !m_previewImages.isEmpty() ||
        !m_admittedPreview.isEmpty() || !m_paintingSpriteIds.isEmpty())
        return -2;
    QStringList texts;
    for (const auto &comment : batch) {
        const auto text = comment.toMap().value("text").toString();
        if (text.isEmpty() || text.size()>128 ||
            m_textSpriteCache.isRegistered(text,DanmakuRenderStyle::kTextPixelSize,m_renderDevicePixelRatio))
            return -3;
        if (!texts.contains(text))
            texts.append(text);
    }
    prepareUpcoming(texts);
    return m_previewBusy ? int(texts.size()) : 0;
}
