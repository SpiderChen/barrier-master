// SPDX-License-Identifier: GPL-2.0-or-later
#include "ExtendedDisplayWindow.h"
#include "barrier/DisplayWire.h"
#include <QtEndian>
#include <QGuiApplication>
#ifdef Q_OS_MAC
void configureDisplaySpace(WId);
bool displaySpaceVisible(WId);
QList<QSize> macDisplayModes(WId);
#endif
#include <QActionGroup>
#include <QMenuBar>
#include <QMenu>
#include <QBuffer>
#include <QImageReader>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QToolTip>
#include <algorithm>

namespace {
void appendWord(QByteArray& b, int value) {
    quint16 be = qToBigEndian(static_cast<quint16>(value));
    b.append(reinterpret_cast<const char*>(&be),2);
}
void appendPosition(QByteArray& data, const QRect& r, QPoint pos) {
    appendWord(data,qBound(0,pos.x()-r.x(),r.width()-1)*65535LL/(r.width()-1));
    appendWord(data,qBound(0,pos.y()-r.y(),r.height()-1)*65535LL/(r.height()-1));
}
unsigned buttonMask(Qt::MouseButtons held) {
    return (held.testFlag(Qt::LeftButton)?1:0) | (held.testFlag(Qt::RightButton)?2:0) |
           (held.testFlag(Qt::MiddleButton)?4:0);
}
int windowsKey(int key) {
    if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9)) return key;
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24) return 0x70 + key - Qt::Key_F1;
    switch (key) {
    case Qt::Key_Escape: return 0x1b;
    case Qt::Key_Tab: case Qt::Key_Backtab: return 9;
    case Qt::Key_Backspace: return 8;
    case Qt::Key_Return: case Qt::Key_Enter: return 13;
    case Qt::Key_Insert: return 0x2d;
    case Qt::Key_Delete: return 0x2e;
    case Qt::Key_Home: return 0x24;
    case Qt::Key_End: return 0x23;
    case Qt::Key_Left: return 0x25;
    case Qt::Key_Up: return 0x26;
    case Qt::Key_Right: return 0x27;
    case Qt::Key_Down: return 0x28;
    case Qt::Key_PageUp: return 0x21;
    case Qt::Key_PageDown: return 0x22;
    case Qt::Key_Shift: return 0x10;
    case Qt::Key_Control: case Qt::Key_Meta: return 0x11;
    case Qt::Key_Alt: return 0x12;
    case Qt::Key_Space: return 0x20;
    case Qt::Key_Equal: return 0xbb;
    case Qt::Key_Minus: return 0xbd;
    case Qt::Key_Comma: return 0xbc;
    case Qt::Key_Period: return 0xbe;
    case Qt::Key_Slash: return 0xbf;
    case Qt::Key_BracketLeft: return 0xdb;
    case Qt::Key_BracketRight: return 0xdd;
    case Qt::Key_Backslash: return 0xdc;
    case Qt::Key_Semicolon: return 0xba;
    case Qt::Key_Apostrophe: return 0xde;
    case Qt::Key_QuoteLeft: return 0xc0;
    default: return 0;
    }
}
}
ExtendedDisplayWindow::ExtendedDisplayWindow(const QString& path, QWidget* parent, bool independent) :
    QWidget(parent,Qt::Window), status_(tr("Opening Windows extended display…")), independent_(independent)
{
#ifdef Q_OS_MAC
    if (QGuiApplication::platformName() == "cocoa") {
        setWindowFlag(Qt::WindowFullscreenButtonHint);
        configureDisplaySpace(winId());
        installMacWheelMonitor();
    }
#endif
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_InputMethodEnabled);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setWindowTitle(tr("Windows extended display"));
    createDisplayMenus();
    resize(960,540);
    moveTimer_.setSingleShot(true);
    moveTimer_.setTimerType(Qt::PreciseTimer);
    connect(&moveTimer_, &QTimer::timeout, this, [this] {
        if (isActiveWindow()) pointer(pendingPointer_,buttons_);
    });
    resizeTimer_.setSingleShot(true);
    connect(&resizeTimer_, &QTimer::timeout, this, &ExtendedDisplayWindow::sendViewportSize);
    watchdog_.setSingleShot(true);
    poll_.setSingleShot(true);
    connect(&watchdog_, &QTimer::timeout, this,[this]{fail(tr("The extended display timed out."));});
    connect(&poll_, &QTimer::timeout, this,[this]{send("P"); watchdog_.start(12000);});
    connect(&socket_, &QLocalSocket::connected,this,[this]{send("O"); send("watch-input"); send("W?"); sendViewportSize(); send("G"+QByteArray::number(videoMbps_));});
    connect(&socket_, &QLocalSocket::readyRead,this,[this]{receive();});
    connect(&socket_, &QLocalSocket::disconnected,this,[this]{
        if (ready_ || watchdog_.isActive()) fail(tr("Barrier disconnected from the Windows host."));
    });
    connect(&socket_, QOverload<QLocalSocket::LocalSocketError>::of(&QLocalSocket::error),
            this,[this](QLocalSocket::LocalSocketError){
        if (watchdog_.isActive() || ready_) fail(tr("Cannot reach the Barrier client. Connect to the Windows host and reopen this window."));
    });
    watchdog_.start(12000);
    socket_.connectToServer(path);
}
ExtendedDisplayWindow::~ExtendedDisplayWindow() {
#ifdef Q_OS_MAC
    removeMacWheelMonitor();
#endif
    disconnect(&socket_, nullptr, this, nullptr);
    socket_.abort();
}
void ExtendedDisplayWindow::fail(const QString& why) {
    poll_.stop(); watchdog_.stop();
    ready_ = false;
    image_ = {};
    status_ = why;
    socket_.abort();
    update();
}
void ExtendedDisplayWindow::send(const QByteArray& data) {
    if (socket_.state() != QLocalSocket::ConnectedState) return;
    quint32 length = qToBigEndian(static_cast<quint32>(data.size()));
    QByteArray packet(reinterpret_cast<const char*>(&length),4);
    packet += data;
    socket_.write(packet);
}
void ExtendedDisplayWindow::sendInput(QByteArray data) {
    if (independent_ && !hostControlsMac_) {
        if (!supportsIndependent_) {
            setWindowTitle(tr("Update Windows Barrier to enable independent input"));
            return;
        }
        data[0] = char(data.at(0) - 'A' + 'a');
    }
    send(data);
    if (poll_.isActive() && poll_.remainingTime()>4) poll_.start(0);
}
void ExtendedDisplayWindow::createDisplayMenus() {
    auto* bar = new QMenuBar(this);
    auto* menu = bar->addMenu(tr("Resolution"));
    auto* choices = new QActionGroup(menu);
    auto addSize = [this,choices](QMenu* parent, const QSize& size) {
        const QString label = size.isEmpty() ? tr("Automatic (match window)") :
                              tr("%1 × %2").arg(size.width()).arg(size.height());
        auto* action = parent->addAction(label);
        action->setData(size);
        action->setCheckable(true);
        choices->addAction(action);
        action->setChecked(size == fixedResolution_);
    };
    const QList<QSize> standard = {{}, {1280,720}, {1920,1080},
                                   {display_wire::maxLongEdge,display_wire::maxShortEdge}};
    for (const auto& size : standard) addSize(menu,size);
    auto* mac = menu->addMenu(tr("Mac display modes"));
    auto populateMacModes = [this,mac,standard,addSize](QList<QSize> modes) {
        modes.append({{1280,800}, {1440,900}, {1470,956}, {1512,982}, {1680,1050},
                      {1710,1107}, {1728,1117}, {1920,1200}, {2304,1440}});
        // Keep a fixed choice available when the viewer moves to another monitor.
        modes.append(fixedResolution_);
        std::sort(modes.begin(),modes.end(),[](QSize a,QSize b) {
            return a.width()==b.width() ? a.height()<b.height() : a.width()<b.width();
        });
        modes.erase(std::unique(modes.begin(),modes.end()),modes.end());
        mac->clear();
        for (const QSize& size : modes) {
            if (display_wire::supportedResolution(size.width(),size.height()) && !standard.contains(size))
                addSize(mac,size);
        }
    };
    populateMacModes({});
#ifdef Q_OS_MAC
    connect(mac,&QMenu::aboutToShow,this,[this,populateMacModes] {
        const WId view = QGuiApplication::platformName()=="cocoa" ? winId() : 0;
        populateMacModes(macDisplayModes(view));
    });
#endif
    connect(choices, &QActionGroup::triggered, this, [this](QAction* action) {
        fixedResolution_ = action->data().toSize();
        sendViewportSize();
    });
    menu->addSeparator();
    auto* received = menu->addAction(QString());
    received->setEnabled(false);
    connect(menu, &QMenu::aboutToShow, this, [this, received] {
        received->setText(image_.isNull() ? tr("Waiting for image") :
                          tr("Stream canvas %1 × %2").arg(canvas_.width()).arg(canvas_.height()));
    });
    auto* playback=bar->addMenu(tr("Video"));
    auto* profiles=new QActionGroup(playback);
    for (int rate : {1,8,20}) {
        auto* action=playback->addAction(rate==1 ? tr("Data saver (1 Mbps)") :
                        rate==8 ? tr("Smooth (8 Mbps)") : tr("High quality (20 Mbps)"));
        action->setData(rate);
        action->setCheckable(true);
        profiles->addAction(action);
        action->setChecked(rate==videoMbps_);
    }
    connect(profiles,&QActionGroup::triggered,this,[this](QAction* a) {
        videoMbps_=a->data().toInt();
        videoDisabled_=false;
        send("G"+QByteArray::number(videoMbps_));
    });
    auto* input=bar->addMenu(tr("Input"));
    auto* routing=new QActionGroup(input);
    systemInputAction_=input->addAction(tr("Windows system pointer"));
    independentInputAction_=input->addAction(tr("Independent app input"));
    for (auto* action : {systemInputAction_,independentInputAction_}) {
        action->setCheckable(true);
        routing->addAction(action);
    }
    (independent_ ? independentInputAction_ : systemInputAction_)->setChecked(true);
    hostInputStatus_=input->addAction(tr("Windows keyboard and mouse are using the system pointer"));
    hostInputStatus_->setEnabled(false);
    hostInputStatus_->setVisible(false);
    connect(routing,&QActionGroup::triggered,this,[this](QAction* action) {
        setIndependentInput(action==independentInputAction_);
    });
    // The Cocoa menu bar belongs to this viewer and takes no desktop space.
    if (!bar->isNativeMenuBar()) bar->resize(bar->sizeHint());
    bar->show();
}
void ExtendedDisplayWindow::setIndependentInput(bool independent) {
    if (independent_==independent) return;
    if (!hostControlsMac_) releaseInput();
    independent_=independent;
    (independent_ ? independentInputAction_ : systemInputAction_)->setChecked(true);
}
void ExtendedDisplayWindow::releaseInput() {
    moveTimer_.stop();
    buttons_=Qt::NoButton;
    wheelRemainder_={};
    send("R");
}
bool ExtendedDisplayWindow::receiveVideo(const QByteArray& p) {
    if (p.size()<=6) return false;
    const int flags=static_cast<unsigned char>(p[1]);
    const QSize canvas(display_wire::word(p.constData()+2),display_wire::word(p.constData()+4));
    if ((flags&~3) || !display_wire::validSize(canvas.width(),canvas.height())) return false;
    if (flags&1) {
        videoBytes_.clear();
        partialCanvas_=canvas;
    }
    if (partialCanvas_!=canvas || unsigned(videoBytes_.size()+p.size()-6)>display_wire::maxVideoAccessUnit)
        return false;
    videoBytes_.append(p.constData()+6,p.size()-6);
    if (!(flags&2)) return true;
    partialCanvas_=QSize();
#ifdef Q_OS_MAC
    if (!videoDisabled_) {
        QImage decoded;
        if (decoder_.decode(videoBytes_,decoded)) {
            refinement_={};
            awaitingRefinement_=true;
            image_=std::move(decoded);
            canvas_=canvas;
            ready_=true;
            update();
        } else {
            videoDisabled_=true;
            send("J");
        }
    }
#endif
    videoBytes_.clear();
    return true;
}
void ExtendedDisplayWindow::sendViewportSize() {
    if (isMinimized() || size().isEmpty() || socket_.state() != QLocalSocket::ConnectedState) return;
    QSize pixels = fixedResolution_.isEmpty() ? size() * devicePixelRatioF() : fixedResolution_;
    display_wire::limitResolution(pixels.rwidth(), pixels.rheight());
    if (pixels.isEmpty() || pixels == sentSize_) return;
    QByteArray data("S");
    appendWord(data, pixels.width());
    appendWord(data, pixels.height());
    send(data);
    sentSize_ = pixels;
}
void ExtendedDisplayWindow::receive() {
    incoming_ += socket_.readAll();
    while (incoming_.size() >= 4) {
        quint32 size = qFromBigEndian<quint32>(incoming_.constData());
        if (!size || size > display_wire::max_update) { fail(tr("Invalid display packet size.")); return; }
        if (incoming_.size() < static_cast<int>(size + 4)) return;
        QByteArray p = incoming_.mid(4,size);
        incoming_.remove(0,4+size);
        if (p == "A") { supportsIndependent_ = true; continue; }
        if (p=="W+") { supportsPositionedWheel_=true; continue; }
        if (p=="host-input" || p=="local-input") {
            const bool relayed = p=="host-input";
            if (independent_ && hostControlsMac_!=relayed) releaseInput();
            hostControlsMac_=relayed;
            hostInputStatus_->setVisible(relayed);
            continue;
        }
        if (p=="I") {
            QToolTip::showText(mapToGlobal(rect().center()),tr("For this target, choose Input → Windows system pointer."),this);
            continue;
        }
        watchdog_.stop();
        if (p[0]=='E') { fail(QString::fromUtf8(p.mid(1))); return; }
        const bool preview = p[0]=='V';
        if (p[0]=='H') {
            if (!receiveVideo(p)) { fail(tr("Invalid video fragment.")); return; }
            if (!(p.at(1)&2)) {
                // The local client already requested the next fragment.
                watchdog_.start(12000);
                continue;
            }
        } else if ((preview && size >= 10) || (p[0]=='F' && size >= 14)) {
            const char* d = p.constData();
            int w = display_wire::word(d+1), h = display_wire::word(d+3);
            QRect patch = preview ? QRect(0,0,w,h) : QRect(display_wire::word(d+5),display_wire::word(d+7),
                                                                display_wire::word(d+9),display_wire::word(d+11));
            QSize encoded = preview ? QSize(display_wire::word(d+5),display_wire::word(d+7)) : patch.size();
            if (!display_wire::validSize(w,h) ||
                encoded.isEmpty() || (preview && (encoded.width()>640 || encoded.height()>640)) ||
                patch.isEmpty() || !QRect(0,0,w,h).contains(patch)) { fail(tr("Invalid display region.")); return; }
            QByteArray jpeg = p.mid(preview ? 9 : 13);
            QBuffer buffer(&jpeg);
            buffer.open(QIODevice::ReadOnly);
            QImageReader reader(&buffer,"jpeg");
            if (reader.size() != encoded) { fail(tr("Invalid display image dimensions.")); return; }
            auto region = reader.read();
            if (region.isNull()) { fail(tr("Cannot decode the display image.")); return; }
            if (applyJpeg(QSize(w,h),patch,std::move(region),preview)) {
                canvas_=QSize(w,h);
                ready_=true;
                update();
            }
        } else if (p != "N" && p != "B") { fail(tr("Invalid extended display update.")); return; }
        if (p == "N") idlePolls_ = std::min(12, idlePolls_+1);
        else if (p != "B") idlePolls_ = 0;
        bool background = isMinimized();
#ifdef Q_OS_MAC
        if (QGuiApplication::platformName() == "cocoa") background |= !displaySpaceVisible(winId());
#endif
        poll_.start(background ? 800 : (p == "N" ? 6+idlePolls_*4 : p == "B" ? 4 : 0));
    }
}
bool ExtendedDisplayWindow::applyJpeg(QSize size, const QRect& patch, QImage region, bool preview) {
    if (preview) {
        refinement_={};
        awaitingRefinement_=true;
        image_=std::move(region);
        return true;
    }

    // A preview is followed by consecutive full-width strips, possibly with
    // idle replies in between. Publish only when every row has arrived.
    if ((awaitingRefinement_ || canvas_!=size) && patch.width()==size.width() &&
        patch.top()==0 && patch.height()<size.height()) {
        refinement_=QImage(size,QImage::Format_RGB32);
        refinementRows_=0;
    }
    if (!refinement_.isNull() && refinement_.size()==size &&
        patch.width()==size.width() && patch.top()==refinementRows_) {
        QPainter(&refinement_).drawImage(patch,region);
        refinementRows_+=patch.height();
        if (refinementRows_<size.height()) return false;
        image_=std::move(refinement_);
    } else {
        if (canvas_!=size || image_.isNull()) {
            image_=QImage(size,QImage::Format_RGB32);
            image_.fill(Qt::black);
        } else if (image_.size()!=size) image_=image_.scaled(size);
        QPainter painter(&image_);
        if (refinement_.size()==size && refinementRows_>0) {
            const QRect completed(0,0,size.width(),refinementRows_);
            painter.drawImage(completed,refinement_,completed);
        }
        painter.drawImage(patch,region);
    }
    refinement_={};
    awaitingRefinement_=false;
    return true;
}
QRect ExtendedDisplayWindow::viewport() const {
    QSize scaled = canvas_.scaled(size(),Qt::KeepAspectRatio);
    return QRect(QPoint((width()-scaled.width())/2,(height()-scaled.height())/2),scaled);
}
void ExtendedDisplayWindow::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(),Qt::black);
    if (!image_.isNull()) {
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(viewport(),image_);
    } else {
        p.setPen(Qt::white);
        p.drawText(rect().adjusted(24,24,-24,-24),Qt::AlignCenter | Qt::TextWordWrap,status_);
    }
}
void ExtendedDisplayWindow::pointer(QPoint pos, Qt::MouseButtons held) {
    const QRect r = viewport();
    if (!ready_ || r.width()<2 || r.height()<2 || (!r.contains(pos) && !buttons_)) return;
    if (held == buttons_ && socket_.bytesToWrite() > 1024) return;
    buttons_ = held;
    QByteArray data("M");
    appendPosition(data,r,pos);
    data.append(static_cast<char>(buttonMask(held)));
    sendInput(data);
}
void ExtendedDisplayWindow::mouseMoveEvent(QMouseEvent* e) {
    if (!ready_ || !isActiveWindow()) return;
    pendingPointer_=e->pos();
    if (!moveTimer_.isActive()) moveTimer_.start(6);
}
void ExtendedDisplayWindow::mousePressEvent(QMouseEvent* e) {
    moveTimer_.stop();
    if (ready_ && viewport().contains(e->pos())) setFocus(Qt::MouseFocusReason);
    pointer(e->pos(),buttons_ | e->button());
}
void ExtendedDisplayWindow::mouseReleaseEvent(QMouseEvent* e) {
    moveTimer_.stop();
    pointer(e->pos(),buttons_ & ~Qt::MouseButtons(e->button()));
}
void ExtendedDisplayWindow::wheelEvent(QWheelEvent* e) {
    if (e->phase()==Qt::ScrollBegin) wheelRemainder_={};
    const QPoint delta=e->pixelDelta().isNull() ? e->angleDelta() : e->pixelDelta()*3;
    if (scrollAt(e->pos(),delta,false)) e->accept();
    else e->ignore();
}
bool ExtendedDisplayWindow::scrollAt(QPoint pos,QPoint delta,bool fromHost) {
    const QRect r=viewport();
    if (!ready_ || r.width()<2 || r.height()<2 || !r.contains(pos)) return false;
    moveTimer_.stop();
    wheelRemainder_+=QPoint(qBound(-32760,delta.x(),32760),qBound(-32760,delta.y(),32760));
    const QPoint steps(wheelRemainder_.x()/120,wheelRemainder_.y()/120);
    const QPoint units=steps*120;
    wheelRemainder_-=units;
    if (units.isNull()) return true;
    auto deliver=[this,fromHost](const QByteArray& packet) {
        if (fromHost) send(packet);
        else sendInput(packet);
    };
    QByteArray data("W");
    if (supportsPositionedWheel_) appendPosition(data,r,pos);
    else {
        QByteArray anchor("M");
        appendPosition(anchor,r,pos);
        anchor.append(char(buttonMask(buttons_)));
        deliver(anchor);
    }
    appendWord(data,units.x());
    appendWord(data,units.y());
    deliver(data);
    return true;
}
void ExtendedDisplayWindow::focusOutEvent(QFocusEvent* e) {
    if (ready_) releaseInput();
    QWidget::focusOutEvent(e);
}
void ExtendedDisplayWindow::textInput(const QString& text) {
    QByteArray data("T");
    for (QChar c : text) {
        appendWord(data,c.unicode());
        if (data.size() >= 125 && !c.isHighSurrogate()) { sendInput(data); data = "T"; }
    }
    if (data.size()>1) sendInput(data);
}
void ExtendedDisplayWindow::inputMethodEvent(QInputMethodEvent* e) {
    if (ready_) textInput(e->commitString());
    e->accept();
}
void ExtendedDisplayWindow::key(QKeyEvent* e) {
    if (!ready_) return;
    bool down = e->type() == QEvent::KeyPress;
    if (!down && e->isAutoRepeat()) return;
    bool shortcut = e->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier);
    if (down && !shortcut && !e->text().isEmpty() && e->text().front().isPrint()) {
        textInput(e->text()); return;
    }
    int vk = windowsKey(e->key());
    if (vk) {
        QByteArray data("K"); data.append(static_cast<char>(vk)); data.append(static_cast<char>(down)); sendInput(data);
    }
}
bool ExtendedDisplayWindow::event(QEvent* e) {
    if (e->type() == QEvent::Resize || e->type() == QEvent::ScreenChangeInternal ||
        e->type() == QEvent::WindowStateChange)
        resizeTimer_.start(350);
#ifdef Q_OS_MAC
    if (e->type()==QEvent::ShortcutOverride || e->type()==QEvent::KeyPress || e->type()==QEvent::KeyRelease) {
        const auto* key = static_cast<QKeyEvent*>(e);
        // Qt maps the Mac Command key to ControlModifier. Reserve native
        // window commands even while the viewer is forwarding keyboard input.
        const bool command = key->modifiers()==Qt::ControlModifier;
        const bool closeWindow = command && key->key()==Qt::Key_W;
        const bool quit = command && key->key()==Qt::Key_Q;
        const bool toggle = key->modifiers()==(Qt::ControlModifier | Qt::MetaModifier) && key->key()==Qt::Key_F;
        if (closeWindow || quit || toggle) {
            if (e->type()==QEvent::KeyPress && !key->isAutoRepeat()) {
                if (closeWindow) close();
                else if (quit) QCoreApplication::quit();
                else if (isFullScreen()) showNormal();
                else showFullScreen();
            }
            e->accept();
            return true;
        }
    }
#endif
    if (e->type()==QEvent::KeyPress || e->type()==QEvent::KeyRelease) {
        key(static_cast<QKeyEvent*>(e)); e->accept(); return true;
    }
    if (e->type()==QEvent::ShortcutOverride && ready_) { e->accept(); return true; }
    return QWidget::event(e);
}
