// Included inside the diagnostic build of DanmakuRenderNode only.
struct QaRef {
    int page, slot, id;
};
QVector<QaRef> m_order;
std::array<QVector<QaRef>, 12> m_perPage;
QVector<InstanceData> m_packed;
QVector<float> m_pageSelector;
struct Issued {
    int end;
    qint64 at;
};
QVector<Issued> m_issued;
void issued(int count) {
    m_stats.submitted += count;
    m_issued.append(Issued{m_stats.submitted, qa::now()});
}
QOpenGLBuffer m_selectVbo;
std::unique_ptr<QOpenGLShaderProgram> m_named;
std::array<int, 12> m_unitLoc{};
qint64 m_sync = 0;
qa::Row m_stats;
int m_unitLimit = -1;
bool m_declined = false;

void qaIndex() {
    const auto tick = qa::now();
    auto &r = qa::render;
    r.size = m_itemSize;
    r.dpr = m_devicePixelRatio;
    m_order.clear();
    for (auto &v : m_perPage)
        v.clear();
    for (const auto &i : currentInstances()) {
        int id = qa::index(i.commentId);
        if (id < 0 || id >= qa::maxIds) {
            ++r.bad;
            continue;
        }
        auto &hit = r.ids[size_t(id)];
        if (hit.snapshot && hit.snapshotSprite != i.spriteId)
            ++r.bad;
        hit.snapshotSprite = i.spriteId;
        hit.snapshot = true;
        hit.lastSnapshot = tick;
        const auto it = m_sprites.constFind(i.spriteId);
        if (it == m_sprites.cend() || it->image.isNull())
            continue;
        hit.image = true;
        const int page = it->pageIndex;
        if (page < 0 || page >= m_atlasPages.size())
            continue;
        hit.placed = true;
        if (!hit.placedAt)
            hit.placedAt = tick;
        auto &list = m_perPage[size_t(page)];
        const QaRef ref{page, int(list.size()), id};
        list.append(ref);
        if (qa::logical())
            m_order.append(ref);
    }
    if (!qa::logical()) {
        for (const auto &page : m_perPage)
            m_order += page;
    }
}

bool qaInitProgram(bool es) {
    if (m_named)
        return true;
    QByteArray prefix =
        es ? "#version 300 es\nprecision mediump float;\nprecision highp int;\n" : "#version 330 core\n";
    const auto vertex = prefix + R"(
        layout(location=0) in vec2 a_localPos;
        layout(location=1) in vec2 a_localUv;
        layout(location=2) in vec4 a_instanceRect;
        layout(location=3) in vec4 a_instanceUvRect;
        layout(location=4) in vec4 a_instanceColor;
        layout(location=5) in float a_page;
        uniform mat4 u_matrix;
        out vec2 v_uv;
        out vec4 v_color;
        flat out int v_page;
        void main(){
          vec2 position=a_instanceRect.xy+(a_localPos*a_instanceRect.zw);
          v_uv=mix(a_instanceUvRect.xy,a_instanceUvRect.zw,a_localUv);
          v_color=a_instanceColor;
          v_page=int(a_page);
          gl_Position=u_matrix*vec4(position,0.0,1.0);
        }
    )";
    auto fragment = prefix + "in vec2 v_uv; in vec4 v_color; flat in int v_page; out vec4 fragColor;\n";
    QByteArray select = "void main(){vec4 tex; switch(v_page){\n";
    for (int i = 0; i < qa::cap(); ++i) {
        const auto n = QByteArray::number(i);
        fragment += "uniform sampler2D u_page" + n + ";\n";
        select += "case " + n + ": tex=textureLod(u_page" + n + ",v_uv,0.0); break;\n";
    }
    // Match 3ccd607's existing alpha-mask operation, including hover tint.
    fragment += select + "default: discard;} fragColor=vec4(v_color.rgb*tex.a,tex.a*v_color.a);}";
    auto p = std::make_unique<QOpenGLShaderProgram>();
    if (!p->addShaderFromSourceCode(QOpenGLShader::Vertex, vertex) ||
        !p->addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) || !p->link())
        return false;
    for (int i = 0; i < qa::cap(); ++i) {
        m_unitLoc[i] = p->uniformLocation(("u_page" + QByteArray::number(i)).constData());
        if (m_unitLoc[i] < 0)
            return false;
    }
    if (!m_selectVbo.create())
        return false;
    m_selectVbo.setUsagePattern(QOpenGLBuffer::DynamicDraw);
    m_named = std::move(p);
    return true;
}

bool qaNamedDraw(const QMatrix4x4 &mvp, bool supported) {
    if (!qa::named() || m_atlasPages.size() < 2 || m_order.isEmpty())
        return false;
    if (!supported || m_declined || m_unitLimit < qa::cap() || qa::rejectProgram) {
        m_stats.fallback = 1;
        return false;
    }
    const auto setup = qa::now();
    if (!qaInitProgram(m_glContext->isOpenGLES()) || !m_named->bind()) {
        m_declined = true;
        m_stats.fallback = 2;
        return false;
    }
    m_stats.setup = qa::now() - setup;
    auto &program = *m_named;
    const auto cleanup = qScopeGuard([&] {
        for (int i = 0; i < 6; ++i) {
            if (i > 1)
                glVertexAttribDivisor(i, 0);
            program.disableAttributeArray(i);
        }
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        program.release();
    });
    m_packed.clear();
    m_pageSelector.clear();
    for (const auto &ref : std::as_const(m_order)) {
        m_packed.append(m_pageInstances.at(ref.page).at(ref.slot));
        m_pageSelector.append(float(ref.page));
    }
    program.setUniformValue("u_matrix", mvp);
    for (int i = 0; i < qa::cap(); ++i) {
        // Do not borrow inactive texture units or allocate placeholder pages.
        program.setUniformValue(m_unitLoc[i], i < m_atlasPages.size() ? i : 0);
        if (i < m_atlasPages.size()) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, m_atlasPages.at(i).texture->textureId());
        }
    }
    glActiveTexture(GL_TEXTURE0);
    const auto attr = [&](int loc, int off, int width, int stride) {
        program.enableAttributeArray(loc);
        program.setAttributeBuffer(loc, GL_FLOAT, off, width, stride);
        if (loc > 1)
            glVertexAttribDivisor(loc, 1);
    };
    if (!m_quadVbo.bind())
        return failNamed();
    attr(0, offsetof(QuadVertex, x), 2, sizeof(QuadVertex));
    attr(1, offsetof(QuadVertex, u), 2, sizeof(QuadVertex));
    if (!m_instanceVbo.bind())
        return failNamed();
    m_instanceVbo.allocate(m_packed.constData(), int(m_packed.size() * sizeof(InstanceData)));
    attr(2, offsetof(InstanceData, x), 4, sizeof(InstanceData));
    attr(3, offsetof(InstanceData, u0), 4, sizeof(InstanceData));
    attr(4, offsetof(InstanceData, r), 4, sizeof(InstanceData));
    if (!m_selectVbo.bind())
        return failNamed();
    m_selectVbo.allocate(m_pageSelector.constData(), int(m_pageSelector.size() * sizeof(float)));
    attr(5, 0, 1, sizeof(float));
    const auto error = glGetError();
    if (error != GL_NO_ERROR) {
        m_stats.error = int(error);
        m_declined = true;
        return true; // Fail this diagnostic. Do not retry after a real GL allocation error.
    }
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, int(m_packed.size()));
    m_stats.single = true;
    issued(int(m_packed.size()));
    return true; // No retry after submission, including on driver error.
}
bool failNamed() {
    m_declined = true;
    m_stats.fallback = 3;
    return false;
}

// Snapshot-order control / pre-draw fallback. One batch per contiguous texture run.
template <typename Geometry, typename Draw>
int qaRuns(const QVector<QVector<Geometry>> &pages, QOpenGLBuffer &buffer, int stride, Draw draw) {
    int count = 0;
    QVector<Geometry> run;
    for (qsizetype i = 0; i < m_order.size();) {
        const auto page = m_order.at(i).page;
        run.clear();
        do {
            const auto first = m_order.at(i++).slot * stride;
            for (int j = 0; j < stride; ++j)
                run.append(pages.at(page).at(first + j));
        } while (i < m_order.size() && m_order.at(i).page == page);
        auto *tex = m_atlasPages.at(page).texture;
        tex->bind(0);
        buffer.allocate(run.constData(), int(run.size() * sizeof(Geometry)));
        draw(int(run.size()));
        tex->release();
        issued(int(run.size() / stride));
        ++count;
    }
    return count;
}

void finishReceipt(qint64 started) {
    auto &r = qa::render;
    auto &f = m_stats;
    f.at = qa::now();
    f.render = f.at - started;
    f.sync = std::exchange(m_sync, 0);
    if (!f.error)
        f.error = int(glGetError());
    f.instances = int(currentInstances().size());
    f.resident = int(m_order.size());
    f.pages = int(m_atlasPages.size());
    f.units = m_unitLimit;
    if (r.rows.size() >= 8192) {
        r.overflow = true;
        return;
    }
    if (r.renderer.isEmpty()) {
        r.renderer = QString::fromLatin1(reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
        r.version = QString::fromLatin1(reinterpret_cast<const char *>(glGetString(GL_VERSION)));
    }
    if (f.error || f.submitted != f.resident || m_runtimeBackend != DanmakuRendererBackend::Atlas)
        ++r.bad;
    else {
        if (qa::replay)
            r.order.clear();
        int batch = 0, index = 0;
        for (const auto &ref : std::as_const(m_order)) {
            while (batch < m_issued.size() && index >= m_issued.at(batch).end)
                ++batch;
            if (batch >= m_issued.size()) {
                ++r.bad;
                break;
            }
            ++index;
            if (qa::replay)
                r.order.push_back(ref.id);
            auto &id = r.ids[size_t(ref.id)];
            if (id.lastDraw == int(r.rows.size()))
                ++r.duplicate;
            id.lastDraw = int(r.rows.size());
            if (!id.first)
                id.first = m_issued.at(batch).at;
        }
    }
    r.rows.push_back(f);
}
