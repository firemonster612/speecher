#pragma once

#include <QByteArray>
#include <QRectF>
#include <QSGMaterial>
#include <QString>

class QSGNode;

namespace speecher {

// One rectangle filled by a fragment shader, whose frame is a uniform block:
// after the matrix and opacity the scene graph sets, kFrameAt bytes in, the
// caller's own std140 bytes. The vertex shader's second attribute is the
// item's own pixels: the batch renderer may move the first into the scene.
class ShaderQuad {
public:
    static constexpr int kFrameAt = 80;

    // Updates the node updatePaintNode was given, or makes one. type is one
    // object per shader pair; vertex and fragment are names in
    // :/speecher/shaders/, without .qsb.
    static QSGNode *update(QSGNode *old, QSGMaterialType *type, const QString &vertex, const QString &fragment,
                           const QRectF &rect, const QByteArray &frame);
};

} // namespace speecher
