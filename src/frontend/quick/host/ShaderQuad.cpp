#include "ShaderQuad.h"

#include <QMatrix4x4>
#include <QSGGeometryNode>
#include <QSGMaterialShader>

#include <cstring>

namespace speecher {

namespace {

constexpr int kMatrixAt = 0;
constexpr int kOpacityAt = 64;

class QuadMaterial : public QSGMaterial {
public:
    QuadMaterial(QSGMaterialType *type, QString vertex, QString fragment)
        : m_type(type)
        , m_vertex(std::move(vertex))
        , m_fragment(std::move(fragment))
    {
        setFlag(Blending);
    }
    QSGMaterialType *type() const override { return m_type; }
    QSGMaterialShader *createShader(QSGRendererInterface::RenderMode) const override;
    int compare(const QSGMaterial *other) const override { return this == other ? 0 : this < other ? -1 : 1; }

    QByteArray frame;

private:
    QSGMaterialType *m_type;
    QString m_vertex;
    QString m_fragment;
};

class QuadShader : public QSGMaterialShader {
public:
    QuadShader(const QString &vertex, const QString &fragment)
    {
        const QString file = QStringLiteral(":/speecher/shaders/%1.qsb");
        setShaderFileName(VertexStage, file.arg(vertex));
        setShaderFileName(FragmentStage, file.arg(fragment));
    }
    bool updateUniformData(RenderState &state, QSGMaterial *material, QSGMaterial *) override
    {
        QByteArray *buffer = state.uniformData();
        const QByteArray &frame = static_cast<QuadMaterial *>(material)->frame;
        Q_ASSERT(buffer->size() >= ShaderQuad::kFrameAt + frame.size());
        if (state.isMatrixDirty()) {
            const QMatrix4x4 matrix = state.combinedMatrix();
            std::memcpy(buffer->data() + kMatrixAt, matrix.constData(), 64);
        }
        if (state.isOpacityDirty()) {
            const float opacity = state.opacity();
            std::memcpy(buffer->data() + kOpacityAt, &opacity, sizeof opacity);
        }
        std::memcpy(buffer->data() + ShaderQuad::kFrameAt, frame.constData(), size_t(frame.size()));
        return true;
    }
};

QSGMaterialShader *QuadMaterial::createShader(QSGRendererInterface::RenderMode) const
{
    return new QuadShader(m_vertex, m_fragment);
}

} // namespace

QSGNode *ShaderQuad::update(QSGNode *old, QSGMaterialType *type, const QString &vertex, const QString &fragment,
                            const QRectF &rect, const QByteArray &frame)
{
    auto *node = static_cast<QSGGeometryNode *>(old);
    if (!node) {
        node = new QSGGeometryNode;
        node->setGeometry(new QSGGeometry(QSGGeometry::defaultAttributes_TexturedPoint2D(), 4));
        node->setFlags(QSGNode::OwnsGeometry | QSGNode::OwnsMaterial);
    }
    if (!node->material() || node->material()->type() != type) {
        node->setMaterial(new QuadMaterial(type, vertex, fragment));
    }
    // The texture coordinates carry the item's own pixels to the shader.
    QSGGeometry::updateTexturedRectGeometry(node->geometry(), rect, rect);
    static_cast<QuadMaterial *>(node->material())->frame = frame;
    node->markDirty(QSGNode::DirtyGeometry | QSGNode::DirtyMaterial);
    return node;
}

} // namespace speecher
