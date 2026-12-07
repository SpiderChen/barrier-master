// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QLocalSocket>
#include <QWidget>
#include <QImage>
#include <QTimer>
#ifdef Q_OS_MAC
#include "MacDisplayVideo.h"
#endif

class ExtendedDisplayWindow : public QWidget {
public:
    ExtendedDisplayWindow(const QString& socketPath, QWidget* parent, bool independent = true);
    ~ExtendedDisplayWindow() override;
    void setIndependentInput(bool);
protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void focusOutEvent(QFocusEvent*) override;
    bool event(QEvent*) override;
    void inputMethodEvent(QInputMethodEvent*) override;
private:
    void send(const QByteArray&);
    void sendInput(QByteArray);
    void receive();
    void createDisplayMenus();
    void releaseInput();
    bool applyJpeg(QSize, const QRect&, QImage, bool preview);
    bool receiveVideo(const QByteArray&);
    void sendViewportSize();
    void fail(const QString&);
    void pointer(QPoint, Qt::MouseButtons);
    bool scrollAt(QPoint position, QPoint delta, bool fromHost);
    void key(QKeyEvent*);
    void textInput(const QString&);
    QRect viewport() const;
    QLocalSocket socket_;
    QTimer watchdog_, poll_, resizeTimer_, moveTimer_;
    QPoint pendingPointer_;
    QPoint wheelRemainder_;
    bool supportsPositionedWheel_=false;
    QSize fixedResolution_, sentSize_;
    QByteArray incoming_, videoBytes_;
    QSize canvas_, partialCanvas_;
    bool videoDisabled_=false;
    int videoMbps_=8;
#ifdef Q_OS_MAC
    MacDisplayVideo decoder_;
    void installMacWheelMonitor();
    void removeMacWheelMonitor();
    void* macWheelMonitor_=nullptr;
#endif
    QImage image_;
    QImage refinement_;
    int refinementRows_ = 0;
    bool awaitingRefinement_ = true;
    bool hostControlsMac_ = false;
    QAction* systemInputAction_;
    QAction* independentInputAction_;
    QAction* hostInputStatus_;
    QString status_;
    bool independent_, supportsIndependent_ = false;
    bool ready_ = false;
    int idlePolls_ = 0;
    Qt::MouseButtons buttons_ = Qt::NoButton;
};
