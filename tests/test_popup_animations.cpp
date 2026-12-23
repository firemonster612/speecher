// The popup's voice animations: how the reflected range and the figures of
// the popup styles move, and that macOS can build their shaders.
#include "common/test_suites.h"

#include "frontend/quick/host/ReflectedRange.h"
#include "frontend/quick/host/VoiceFigure.h"

#include <QFile>
#include <QTest>
#if defined(Q_OS_MACOS)
#include <rhi/qrhi.h>
#endif

#include <algorithm>
#include <memory>

using namespace speecher;

namespace {

class PopupAnimationsTests : public QObject {
    Q_OBJECT

private slots:
    // Listening, the voice opens the range and moves its clock; paused, the
    // range closes and stills, and further frames change nothing. With
    // reduced motion its clock never moves and every ridge holds one level.
    void rangeFollowsTheVoice()
    {
        ReflectedRange range;
        range.setListening(true);
        range.setLevel(0.9);
        for (int frame = 0; frame < 60; ++frame) {
            range.advance(1.0 / 60);
        }
        QVERIFY(range.voice().history()[0] > 0.5f);
        QVERIFY(range.voice().time() > 0.9);

        range.setListening(false);
        int frames = 0;
        while (range.moving() && frames < 600) {
            range.advance(1.0 / 60);
            ++frames;
        }
        QVERIFY2(frames < 300, qPrintable(QString::number(frames)));
        const qreal time = range.voice().time();
        const auto history = range.voice().history();
        range.advance(1.0 / 60);
        QCOMPARE(range.voice().time(), time);
        QVERIFY(range.voice().history() == history);

        ReflectedRange calm;
        calm.setProperty("movement", 0);
        calm.setListening(true);
        calm.setLevel(0.9);
        for (int frame = 0; frame < 120; ++frame) {
            calm.advance(1.0 / 60);
        }
        const auto &held = calm.voice().history();
        QCOMPARE(calm.voice().time(), 0.0);
        QVERIFY(held[0] > 0.2f);
        QVERIFY(std::ranges::all_of(held, [&held](float sample) { return sample == held[0]; }));
    }

    void figureFollowsADictation_data()
    {
        QTest::addColumn<FigureMotion::Style>("style");
        QTest::addColumn<double>("work");
        for (const double work : {0.1, 1.0, 20.0}) {
            QTest::addRow("cut, %g s of work", work) << FigureMotion::Style::Cut << work;
            QTest::addRow("exposure, %g s of work", work) << FigureMotion::Style::Exposure << work;
            QTest::addRow("hot echo, %g s of work", work) << FigureMotion::Style::HotEcho << work;
            QTest::addRow("trace, %g s of work", work) << FigureMotion::Style::Trace << work;
        }
    }
    // However long the words are worked on, the figure stays up and moving
    // until the text is out, then ends by itself within a second and a half.
    void figureFollowsADictation()
    {
        QFETCH(FigureMotion::Style, style);
        QFETCH(double, work);
        constexpr double frame = 1.0 / 60;
        FigureMotion motion;
        motion.setStyle(style);
        QVERIFY(motion.gone());
        FigureMotion::Now now{.shown = true, .level = 0.6};
        for (double t = 0; t < 2; t += frame) {
            motion.step(frame, now);
        }
        QVERIFY(motion.frame().history[0] > 0.5f);

        now.working = true;
        for (double t = 0; t < work; t += frame) {
            motion.step(frame, now);
            QVERIFY(!motion.gone());
        }
        // Moving is more than its clocks running.
        const auto pose = [&motion] {
            FigureFrame still = motion.frame();
            still.time = still.age = 0;
            return QByteArray(reinterpret_cast<const char *>(&still), sizeof still);
        };
        const QByteArray before = pose();
        motion.step(frame, now);
        QVERIFY(pose() != before);

        now.shown = false;
        double ending = 0;
        for (; ending < 5 && !motion.gone(); ending += frame) {
            motion.step(frame, now);
        }
        QVERIFY2(ending > 0.4 && ending < 1.5, qPrintable(QString::number(ending)));

        // The next dictation starts it afresh.
        now = {.shown = true};
        motion.step(frame, now);
        QVERIFY(!motion.gone());
        QVERIFY(motion.frame().age < 0.1f);
        QCOMPARE(motion.frame().travel, 0.0f);
    }

    // With reduced motion a figure's own clock never runs, and it still goes.
    void figureHoldsStillWithReducedMotion()
    {
        for (const auto style : {FigureMotion::Style::Cut, FigureMotion::Style::Exposure, FigureMotion::Style::HotEcho,
                                 FigureMotion::Style::Trace}) {
            FigureMotion motion;
            motion.setStyle(style);
            FigureMotion::Now now{.shown = true, .level = 0.6, .calm = true};
            for (int frame = 0; frame < 240; ++frame) {
                motion.step(1.0 / 60, now);
            }
            QCOMPARE(motion.frame().time, 0.0f);
            QCOMPARE(motion.frame().travel, 0.0f);
            QVERIFY(motion.frame().history[0] > 0.2f);
            now.shown = false;
            for (int frame = 0; frame < 60; ++frame) {
                motion.step(1.0 / 60, now);
            }
            QVERIFY(motion.gone());
        }
    }

    // The popup's animations are shaders, which Qt translates to Metal's
    // language on macOS. Every frame of one needs its pipeline.
    void popupShadersBuildMetalPipelines_data()
    {
        QTest::addColumn<QString>("vertexName");
        QTest::addColumn<QString>("fragmentName");
        QTest::newRow("reflectedrange") << QStringLiteral("reflectedrange.vert") << QStringLiteral("reflectedrange.frag");
        for (const char *figure : {"cut", "exposure", "hotecho", "trace"}) {
            QTest::newRow(figure) << QStringLiteral("voicefigure.vert") << QString::fromLatin1(figure) + QStringLiteral(".frag");
        }
    }
    void popupShadersBuildMetalPipelines()
    {
#if !defined(Q_OS_MACOS)
        QSKIP("Metal is macOS only");
#else
        QRhiMetalInitParams params;
        std::unique_ptr<QRhi> rhi(QRhi::create(QRhi::Metal, &params));
        if (!rhi) {
            QSKIP("No Metal device");
        }
        const auto shader = [](const QString &name) {
            QFile file(QStringLiteral(":/speecher/shaders/") + name);
            return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
        };
        QFETCH(QString, vertexName);
        QFETCH(QString, fragmentName);
        const QShader vertex = shader(vertexName + QStringLiteral(".qsb"));
        const QShader fragment = shader(fragmentName + QStringLiteral(".qsb"));
        QVERIFY(vertex.isValid() && fragment.isValid());

        std::unique_ptr<QRhiTexture> texture(rhi->newTexture(QRhiTexture::RGBA8, {8, 8}, 1, QRhiTexture::RenderTarget));
        QVERIFY(texture->create());
        std::unique_ptr<QRhiTextureRenderTarget> target(rhi->newTextureRenderTarget({texture.get()}));
        std::unique_ptr<QRhiRenderPassDescriptor> pass(target->newCompatibleRenderPassDescriptor());
        std::unique_ptr<QRhiBuffer> uniforms(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                                            fragment.description().uniformBlocks().first().size));
        QVERIFY(uniforms->create());
        std::unique_ptr<QRhiShaderResourceBindings> bindings(rhi->newShaderResourceBindings());
        bindings->setBindings({QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, uniforms.get())});
        QVERIFY(bindings->create());

        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages({{QRhiShaderStage::Vertex, vertex}, {QRhiShaderStage::Fragment, fragment}});
        QRhiVertexInputLayout layout;
        // QSGGeometry::defaultAttributes_TexturedPoint2D: position, then the item's pixels.
        layout.setBindings({{16}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}, {0, 1, QRhiVertexInputAttribute::Float2, 8}});
        pipeline->setVertexInputLayout(layout);
        pipeline->setShaderResourceBindings(bindings.get());
        pipeline->setRenderPassDescriptor(pass.get());
        QVERIFY(pipeline->create());
#endif
    }
};

} // namespace

SPEECHER_TEST_SUITE(popup_animations, PopupAnimationsTests)
#include "test_popup_animations.moc"
