// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QLocalSocket>
#include <QWidget>
#include <QImage>
#include <QTimer>

class ExtendedDisplayWindow : public QWidget {
public:
    ExtendedDisplayWindow(const QString& socketPath, QWidget* parent, bool independent = true);
    ~ExtendedDisplayWindow() override;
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
    void createResolutionMenu();
    void sendViewportSize();
    void fail(const QString&);
    void pointer(QPoint, Qt::MouseButtons);
    void key(QKeyEvent*);
    void textInput(const QString&);
    QRect viewport() const;
    QLocalSocket socket_;
    QTimer watchdog_, poll_, resizeTimer_;
    QSize fixedResolution_, sentSize_;
    QByteArray incoming_;
    QImage image_;
    QString status_;
    bool independent_, supportsIndependent_ = false;
    bool ready_ = false;
    int idlePolls_ = 0;
    unsigned buttons_ = 0;
};
