"""Instrument the Windows tests only, after first-ink/stage.py generated both exact action trees."""
from pathlib import Path
import json
from hashlib import sha256
import sys

here = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve()
origin = json.loads((root/'source.json').read_bytes())
expected = {'gui':'728ab1e4149a1adc1f8184a9cb67dfcdc592ae75a8a525e441ffe35becd1ba72',
            'worker':'b6bb47f1ab70ddf0c6a0d26945d27a0428c1d6bae97255f61c74d8941453ce5c'}
assert origin['main'] == '03c080b5b08caac9446f4648b16967850efe7db4'
assert origin['staged_src_sha256'] == expected
report = dict(source=expected, tests={}, control='40564820f9ed97982b4ece637275df37433d9b97')
for arm in expected:
    base = root/arm/'src'
    tree = sorted((f.relative_to(base).as_posix(),f) for f in base.rglob('*') if f.is_file())
    assert sha256(b''.join(name.encode()+b'\0'+sha256(f.read_bytes()).digest() for name,f in tree)).hexdigest() == expected[arm]
    fixture = root/arm/'tests/e2e/rendernode_alignment_e2e.cpp'
    assert sha256(fixture.read_bytes()).hexdigest() == origin['fixtures'][arm]
    text = fixture.read_text(encoding='utf8')
    decl = '    void firstInk_data();'
    marker = 'void RenderNodeAlignmentE2E::firstInk_data() {'
    main = '    QGuiApplication app(argc, argv);'
    assert all(text.count(s) == 1 for s in (decl,marker,main))
    text = text.replace(decl, '    void desktopInk_data();\n    void desktopInk();\n'+decl)
    text = text.replace(marker, '#include "comments/CommentTimeline.hpp"\n'+(here/'surface.inc').read_text(encoding='utf8')+'\n'+marker)
    text = text.replace(main, main+'''
    if (QGuiApplication::platformName() != "windows" || QByteArray(qVersion()) != "6.12.1" || !localQt())
        return 79;
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);''')
    for tag in ('INK_RENDERER','WINDOW_RENDERER'):
        line = f'    qInfo() << "{tag}"'
        assert text.count(line)==1
        text = text.replace(line, '    QVERIFY(attestGl(&context));\n'+line)
    fixture.write_bytes(text.encode())
    report['tests'][arm] = sha256(fixture.read_bytes()).hexdigest()
(root/'native.json').write_bytes((json.dumps(report,indent=2)+'\n').encode())
print(report)
