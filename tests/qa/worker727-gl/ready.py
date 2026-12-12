"""Equal readiness only in the manual render-control fixture. Keep the live node tests asynchronous."""
from pathlib import Path
import sys

path = Path(sys.argv[1])/"tests/e2e/rendernode_alignment_e2e.cpp"
text = path.read_text(encoding="utf8")
def change(old,new):
    global text
    if text.count(old)!=1: raise RuntimeError(old)
    text=text.replace(old,new)

change('    const auto capture = [&] {','''    const auto ready = [&] {
        if(!controller.m_asyncRaster || controller.m_paintingSpriteIds.isEmpty()) return;
        QDeadlineTimer timeout(3000);
        while(!controller.m_rasterWorker.hasReadyResult() && !timeout.hasExpired())
            QThread::yieldCurrentThread();
        if(!controller.collectReadySpriteRaster()) qFatal("worker deadline in manual fixture");
    };
    const auto capture = [&] {
        ready();''')
change('    QVariantList exits;', '    ready();\n    QVariantList exits;')
change('    const auto queuedA = controllerA.takePendingSpriteUploads(1000);','''    QTRY_VERIFY_WITH_TIMEOUT(controllerA.m_paintingSpriteIds.isEmpty(),2000);
    const auto queuedA = controllerA.takePendingSpriteUploads(1000);''')
change('    const auto visible = capture();','''    const auto visible = capture();
    for(const QImage *image: {&atlas,&visible}) {
        const QByteArrayView pixels(reinterpret_cast<const char *>(image->constBits()), image->sizeInBytes());
        qInfo().noquote()<<"READY_GL_SHA"<<QCryptographicHash::hash(pixels,QCryptographicHash::Sha256).toHex();
    }''')
path.write_bytes(('#include <QDeadlineTimer>\n'+text).encode())
