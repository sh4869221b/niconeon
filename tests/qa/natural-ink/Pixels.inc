    // Sidecar follows the exact VBO append order. This diagnostic rejects
    // non-instanced paths and never changes the user's renderer selection.
    std::array<QVector<int>, kMaxAtlasPages> qaIds;
    std::array<int, 64> qaAttempts{};
    struct Sample {
        int id;
        QRect rect;
        QByteArray before;
    };
    QVector<Sample> probes(int page, const QMatrix4x4 &mvp, const QSize &size) {
        QVector<Sample> result;
        const auto project = [&](double x, double y) {
            const auto p = mvp.map(QVector3D(float(x),float(y),0));
            return QPointF((p.x()+1)*size.width()/2.,(p.y()+1)*size.height()/2.);
        };
        for (const auto &i : currentInstances()) {
            const int id = i.commentId.toInt();
            if (id <= 0 || id >= int(qaAttempts.size())) {
                Natural::invalid.store(true);
                continue;
            }
            if (qaAttempts[id] >= 3 || !qaIds[page].contains(id) ||
                i.x < 0 || i.x+44 >= m_itemSize.width())
                continue;
            // Exclude every other instance's entire quad, not just its ink.
            QRectF patch(i.x+1, i.y+1, 42, DanmakuRenderStyle::kItemHeightPx-2);
            bool clear = true;
            for (const auto &other : currentInstances()) {
                if (other.commentId != i.commentId &&
                    patch.intersects(QRectF(other.x,other.y,other.widthEstimate,DanmakuRenderStyle::kItemHeightPx))) {
                    clear = false;
                    break;
                }
            }
            if (!clear)
                continue;
            const QRectF mapped(project(patch.left(),patch.top()),project(patch.right(),patch.bottom()));
            const QRectF box = mapped.normalized();
            QRect rect(int(std::ceil(box.x())),int(std::ceil(box.y())),
                       int(std::floor(box.width()))-1,int(std::floor(box.height()))-1);
            if (!rect.isValid() || !QRect(QPoint(),size).contains(rect) || rect.width()>256 || rect.height()>256)
                continue;
            GLint pack=0;
            glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&pack);
            if (pack) { Natural::invalid.store(true); continue; }
            for (auto key : {GL_PACK_ROW_LENGTH, GL_PACK_SKIP_PIXELS, GL_PACK_SKIP_ROWS}) {
                glGetIntegerv(key, &pack);
                if (pack) Natural::invalid.store(true);
            }
            glGetIntegerv(GL_PACK_ALIGNMENT, &pack);
            if (pack > 4 || Natural::invalid.load()) { Natural::invalid.store(true); continue; }
            ++qaAttempts[id];
            Sample sample{id,rect,QByteArray(rect.width()*rect.height()*4,0)};
            glReadPixels(rect.x(),rect.y(),rect.width(),rect.height(),GL_RGBA,GL_UNSIGNED_BYTE,sample.before.data());
            result.append(std::move(sample));
        }
        return result;
    }
    void submitted(int page, int count, const QVector<Sample> &samples) {
        const qint64 stamp = Natural::now();
        if (qaIds[page].size()!=count)
            Natural::invalid.store(true);
        for (int id : std::as_const(qaIds[page]))
            Natural::note("gl",id,Natural::draws,page,0,0,0,stamp);
        for (const auto &sample : samples) {
            const auto &r = sample.rect;
            QByteArray after(sample.before.size(),0);
            glReadPixels(r.x(),r.y(),r.width(),r.height(),GL_RGBA,GL_UNSIGNED_BYTE,after.data());
            int changed = 0;
            for (int j=0; j<after.size(); j+=4) {
                int gain = 0;
                for (int ch=0; ch<3; ++ch)
                    gain += int(quint8(after[j+ch])) - int(quint8(sample.before[j+ch]));
                changed += gain >= 24;
            }
            Natural::note("pixels",sample.id,Natural::draws,changed,r.width(),r.height());
            if (changed)
                qaAttempts[sample.id] = 3;
        }
    }
