#include "VibeSurfaceView.h"
#include "core/viewmodels/Vibe3DViewModel.h"

#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QSGTexture>

VibeSurfaceView::VibeSurfaceView(QQuickItem *parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
}

QObject *VibeSurfaceView::viewModel() const
{
    return vm_.data();
}

void VibeSurfaceView::setViewModel(QObject *vm)
{
    auto *typed = qobject_cast<OWzx::Vibe3DViewModel *>(vm);
    if (vm_.data() == typed)
        return;
    if (vm_)
        disconnect(vm_, nullptr, this, nullptr);
    vm_ = typed;
    if (vm_) {
        connect(vm_, &OWzx::Vibe3DViewModel::surfaceFrameChanged, this, &VibeSurfaceView::syncFrame);
        connect(vm_, &OWzx::Vibe3DViewModel::changed, this, &VibeSurfaceView::syncFrame);
    }
    emit viewModelChanged();
    syncFrame();
}

void VibeSurfaceView::setViewIndex(int index)
{
    if (viewIndex_ == index)
        return;
    viewIndex_ = index;
    emit viewIndexChanged();
    syncFrame();
}

void VibeSurfaceView::syncFrame()
{
    const QImage next = vm_ ? vm_->surfaceImage(viewIndex_) : QImage();
    if (next.isNull()) {
        if (!vm_ || vm_->viewCount() == 0) {
            if (!currentImage_.isNull()) {
                currentImage_ = {};
                textureDirty_ = true;
                emit frameChanged();
                update();
            }
        }
        return;
    }
    if (next.cacheKey() == currentImage_.cacheKey())
        return;
    currentImage_ = next;
    textureDirty_ = true;
    ++frameSerial_;
    emit frameChanged();
    update();
}

QSGNode *VibeSurfaceView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    if (currentImage_.isNull() || width() <= 0.0 || height() <= 0.0 || !window()) {
        delete oldNode;
        return nullptr;
    }

    auto *node = static_cast<QSGSimpleTextureNode *>(oldNode);
    if (!node) {
        node = new QSGSimpleTextureNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
        textureDirty_ = true;
    }

    if (textureDirty_ || !node->texture()) {
        if (QSGTexture *tex = window()->createTextureFromImage(
                currentImage_, QQuickWindow::TextureHasAlphaChannel)) {
            node->setTexture(tex);
        }
        textureDirty_ = false;
    }

    node->setRect(boundingRect());
    return node;
}
