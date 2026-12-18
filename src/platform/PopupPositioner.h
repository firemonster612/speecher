#pragma once

#include <QObject>

namespace speecher {

class PopupSurface;

class PopupPositioner : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    // Called once before the popup is first shown.
    virtual void configurePopup(PopupSurface &) {}

    virtual void positionBottomCenter(PopupSurface &surface) = 0;
};

} // namespace speecher
