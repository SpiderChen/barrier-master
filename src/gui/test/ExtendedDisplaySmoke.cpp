// SPDX-License-Identifier: GPL-2.0-or-later
#include "ExtendedDisplayWindow.h"
#include "client/DisplayLocalSocket.h"
#include "barrier/DisplayWire.h"
#include <QApplication>
#include <QBuffer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>

// Exercise the exact GUI and local core transport against a deterministic
// virtual-monitor frame. Runs on a macOS runner without accessibility access.
int main(int argc, char** argv) {
    QApplication app(argc,argv);
    app.setQuitOnLastWindowClosed(false);
    QTemporaryDir directory("/tmp/barrier-smoke-XXXXXX");
    const auto path = directory.filePath("viewer");
    DisplayLocalSocket core;
    if (!core.listenAt(path.toLocal8Bit().constData())) return 1;
    QImage patch(80,40,QImage::Format_RGB32);
    patch.fill(Qt::red);
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    if (!patch.save(&buffer,"JPEG")) return 2;
    std::string frame = "F";
    for (int n : {1920,960,920,460,80,40}) display_wire::append(frame,n);
    frame += jpeg.toStdString();
    std::string preview = "V";
    for (int n : {1920,960,80,40}) display_wire::append(preview,n);
    patch.fill(Qt::blue);
    QByteArray motion;
    QBuffer motionBuffer(&motion);
    motionBuffer.open(QIODevice::WriteOnly);
    if (!patch.save(&motionBuffer,"JPEG")) return 2;
    preview += motion.toStdString();
    auto* viewer = new ExtendedDisplayWindow(path,nullptr);
    viewer->resize(400,300);
    viewer->show();
    bool opened=false, rendered=false, pressed=false, released=false, typed=false;
    bool previewed=false, refined=false, resized=false;
    QTimer timer;
    QObject::connect(&timer,&QTimer::timeout,[&]{
        core.poll([&](const std::string& m){
            if (m=="O") { opened=true; core.reply("N"); }
            else if (m.size()==5 && m[0]=='S') {
                QSize requested(display_wire::word(m.data()+1), display_wire::word(m.data()+3));
                if (typed && requested != viewer->size()*viewer->devicePixelRatioF()) { app.exit(7); return; }
                core.reply("A");
                if (typed && viewer->width()==500) { resized=true; viewer->close(); }
            }
            else if (m=="P" && !previewed) { previewed=true; core.reply(preview); }
            else if (m=="P" && !refined) {
                auto pixels = viewer->grab().toImage();
                if (pixels.pixelColor(pixels.width()/2,pixels.height()/2).blue()>200) {
                    refined=true;
                    core.reply(frame);
                    return;
                }
                app.exit(8);
            }
            else if (m=="P" && !rendered) {
                auto pixels = viewer->grab().toImage();
                if (pixels.pixelColor(pixels.width()/2,pixels.height()/2).red()<200 ||
                    pixels.pixelColor(2,2).red()>25 ||
                    pixels.pixelColor(pixels.width()/4,pixels.height()/2).blue()<200) { app.exit(3); return; }
                rendered=true;
                QPointF center(200,150);
                QMouseEvent press(QEvent::MouseButtonPress,center,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease,center,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
                QApplication::sendEvent(viewer,&press);
                QApplication::sendEvent(viewer,&release);
                QKeyEvent key(QEvent::KeyPress,Qt::Key_X,Qt::NoModifier,"x");
                QApplication::sendEvent(viewer,&key);
                core.reply("N");
            }
            else if (m.size()==6 && m[0]=='m') {
                if (std::abs(int(display_wire::word(&m[1]))-32768)>400 ||
                    std::abs(int(display_wire::word(&m[3]))-32768)>400) { app.exit(4); return; }
                if (m[5]==1) pressed=true;
                if (m[5]==0 && pressed) released=true;
            }
            else if (m.size()==3 && m[0]=='t' && display_wire::word(&m[1])=='x') {
                typed=true;
                viewer->resize(500,350);
            }
            else if (m=="C") {
                std::printf("viewer open=%d rendered=%d click=%d release=%d text=%d close=1\n",
                            opened,rendered,pressed,released,typed);
                app.exit(opened && rendered && pressed && released && typed && resized ? 0 : 5);
            }
        });
    });
    timer.start(5);
    QTimer::singleShot(10000,&app,[&]{app.exit(6);});
    return app.exec();
}
