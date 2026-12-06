// SPDX-License-Identifier: GPL-2.0-or-later
#include "ExtendedDisplayWindow.h"
#include "barrier/DisplayWire.h"
#include <QtEndian>
#include <QBuffer>
#include <QImageReader>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>

namespace {
void appendWord(QByteArray& b, int value) {
    quint16 be = qToBigEndian(static_cast<quint16>(value));
    b.append(reinterpret_cast<const char*>(&be),2);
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
ExtendedDisplayWindow::ExtendedDisplayWindow(const QString& path, QWidget* parent) :
    QWidget(parent,Qt::Window), status_(tr("Opening Windows extended display…"))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_InputMethodEnabled);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setWindowTitle(tr("Windows extended display"));
    resize(960,540);
    watchdog_.setSingleShot(true);
    poll_.setSingleShot(true);
    connect(&watchdog_, &QTimer::timeout, this,[this]{fail(tr("The extended display timed out."));});
    connect(&poll_, &QTimer::timeout, this,[this]{send("P"); watchdog_.start(12000);});
    connect(&socket_, &QLocalSocket::connected,this,[this]{send("O");});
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
void ExtendedDisplayWindow::receive() {
    incoming_ += socket_.readAll();
    while (incoming_.size() >= 4) {
        quint32 size = qFromBigEndian<quint32>(incoming_.constData());
        if (!size || size > display_wire::max_update) { fail(tr("Invalid display packet size.")); return; }
        if (incoming_.size() < static_cast<int>(size + 4)) return;
        QByteArray p = incoming_.mid(4,size);
        incoming_.remove(0,4+size);
        watchdog_.stop();
        if (p[0]=='E') { fail(QString::fromUtf8(p.mid(1))); return; }
        if (p[0]=='F' && size >= 14) {
            const char* d = p.constData();
            int w = display_wire::word(d+1), h = display_wire::word(d+3);
            QRect patch(display_wire::word(d+5),display_wire::word(d+7),
                        display_wire::word(d+9),display_wire::word(d+11));
            if (!w || !h || w>display_wire::width || h>display_wire::height ||
                patch.isEmpty() || !QRect(0,0,w,h).contains(patch)) { fail(tr("Invalid display region.")); return; }
            QByteArray jpeg = p.mid(13);
            QBuffer buffer(&jpeg);
            buffer.open(QIODevice::ReadOnly);
            QImageReader reader(&buffer,"jpeg");
            if (reader.size() != patch.size()) { fail(tr("Invalid display image dimensions.")); return; }
            auto region = reader.read();
            if (region.isNull()) { fail(tr("Cannot decode the display image.")); return; }
            if (image_.size() != QSize(w,h)) {
                image_ = QImage(w,h,QImage::Format_RGB32);
                image_.fill(Qt::black);
            }
            QPainter painter(&image_);
            painter.drawImage(patch.topLeft(),region);
            ready_ = true;
            update();
        } else if (p != "N" && p != "B") { fail(tr("Invalid extended display update.")); return; }
        poll_.start(isMinimized() ? 800 : (p == "N" && ready_ ? 140 : 25));
    }
}
QRect ExtendedDisplayWindow::viewport() const {
    QSize scaled = image_.size().scaled(size(),Qt::KeepAspectRatio);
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
    const unsigned mask = (held.testFlag(Qt::LeftButton)?1:0) | (held.testFlag(Qt::RightButton)?2:0) |
                          (held.testFlag(Qt::MiddleButton)?4:0);
    if (mask == buttons_ && socket_.bytesToWrite() > 1024) return;
    buttons_ = mask;
    QByteArray data("M");
    appendWord(data,qBound(0,pos.x()-r.x(),r.width()-1)*65535LL/(r.width()-1));
    appendWord(data,qBound(0,pos.y()-r.y(),r.height()-1)*65535LL/(r.height()-1));
    data.append(static_cast<char>(mask));
    send(data);
}
void ExtendedDisplayWindow::mouseMoveEvent(QMouseEvent* e) {
    if (isActiveWindow()) pointer(e->pos(),e->buttons());
}
void ExtendedDisplayWindow::mousePressEvent(QMouseEvent* e) { pointer(e->pos(),e->buttons()); }
void ExtendedDisplayWindow::mouseReleaseEvent(QMouseEvent* e) { pointer(e->pos(),e->buttons()); }
void ExtendedDisplayWindow::wheelEvent(QWheelEvent* e) {
    if (!ready_ || !isActiveWindow() || !viewport().contains(e->pos())) return;
    pointer(e->pos(),e->buttons());
    QPoint delta = e->angleDelta();
    if (delta.isNull()) delta = e->pixelDelta();
    QByteArray data("W"); appendWord(data,delta.x()); appendWord(data,delta.y()); send(data);
}
void ExtendedDisplayWindow::focusOutEvent(QFocusEvent* e) {
    if (ready_) send("R");
    buttons_ = 0;
    QWidget::focusOutEvent(e);
}
void ExtendedDisplayWindow::textInput(const QString& text) {
    QByteArray data("T");
    for (QChar c : text) {
        appendWord(data,c.unicode());
        if (data.size() >= 125 && !c.isHighSurrogate()) { send(data); data = "T"; }
    }
    if (data.size()>1) send(data);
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
        QByteArray data("K"); data.append(static_cast<char>(vk)); data.append(static_cast<char>(down)); send(data);
    }
}
bool ExtendedDisplayWindow::event(QEvent* e) {
    if (e->type()==QEvent::KeyPress || e->type()==QEvent::KeyRelease) {
        key(static_cast<QKeyEvent*>(e)); e->accept(); return true;
    }
    if (e->type()==QEvent::ShortcutOverride && ready_) { e->accept(); return true; }
    return QWidget::event(e);
}
