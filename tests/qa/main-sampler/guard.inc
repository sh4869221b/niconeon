const auto version = ctx->format().version();
const bool supported = version >= (ctx->isOpenGLES() ? qMakePair(3, 0) : qMakePair(3, 3));
const bool guard = qa::named() && m_atlasPages.size() >= 2 && supported;
const bool probe = guard && bool(qa::probe);
if (probe)
    qa::probe(true);
if (guard && m_unitLimit < 0) {
    GLint fragment = 0, combined = 0;
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &fragment);
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &combined);
    m_unitLimit = std::min(fragment, combined);
    if (qa::unitLimit)
        m_unitLimit = std::min(m_unitLimit, qa::unitLimit);
}
const int units = !guard ? 0 : (m_unitLimit >= qa::cap() ? int(m_atlasPages.size()) : 1);
std::array<GLint, 12> textures{}, samplers{};
GLint activeUnit = 0, previousPbo = 0;
constexpr std::array<GLenum, 6> unpack{GL_UNPACK_ALIGNMENT,   GL_UNPACK_ROW_LENGTH,   GL_UNPACK_SKIP_ROWS,
                                       GL_UNPACK_SKIP_PIXELS, GL_UNPACK_IMAGE_HEIGHT, GL_UNPACK_SKIP_IMAGES};
std::array<GLint, unpack.size()> unpackState{};
if (guard) {
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeUnit);
    for (int unit = units - 1; unit >= 0; --unit) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &textures[unit]);
        glGetIntegerv(GL_SAMPLER_BINDING, &samplers[unit]);
        glBindSampler(unit, 0);
    }
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &previousPbo);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    for (unsigned i = 0; i < unpack.size(); ++i) {
        glGetIntegerv(unpack[i], &unpackState[i]);
        glPixelStorei(unpack[i], i == 0 ? 1 : 0);
    }
}
const auto restore = qScopeGuard([&] {
    if (!guard)
        return;
    for (int unit = 0; unit < units; ++unit) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, GLuint(textures[unit]));
        glBindSampler(unit, GLuint(samplers[unit]));
    }
    glActiveTexture(GLenum(activeUnit));
    for (unsigned i = 0; i < unpack.size(); ++i)
        glPixelStorei(unpack[i], unpackState[i]);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(previousPbo));
    if (probe)
        qa::probe(false);
});
