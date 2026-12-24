#pragma once

#include <QImage>
#include <QPointer>
#include <QQuickItem>
#include <QtQml/qqmlregistration.h>

namespace OWzx {
class Vibe3DViewModel;
}

class VibeSurfaceView : public QQuickItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject *viewModel READ viewModel WRITE setViewModel NOTIFY viewModelChanged)
    Q_PROPERTY(int viewIndex READ viewIndex WRITE setViewIndex NOTIFY viewIndexChanged)
    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY frameChanged)
    Q_PROPERTY(quint64 frameSerial READ frameSerial NOTIFY frameChanged)

public:
    explicit VibeSurfaceView(QQuickItem *parent = nullptr);

    QObject *viewModel() const;
    void setViewModel(QObject *vm);

    int viewIndex() const { return viewIndex_; }
    void setViewIndex(int index);

    bool hasFrame() const { return !currentImage_.isNull(); }
    quint64 frameSerial() const { return frameSerial_; }

signals:
    void viewModelChanged();
    void viewIndexChanged();
    void frameChanged();

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

private:
    void syncFrame();

    QPointer<OWzx::Vibe3DViewModel> vm_;
    int viewIndex_ = 0;
    QImage currentImage_;
    bool textureDirty_ = false;
    quint64 frameSerial_ = 0;
};
