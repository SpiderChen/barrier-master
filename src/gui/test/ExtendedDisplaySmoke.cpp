// SPDX-License-Identifier: GPL-2.0-or-later
#include "ExtendedDisplayWindow.h"
#include "client/DisplayLocalSocket.h"
#include "barrier/DisplayWire.h"
#include <QActionGroup>
#include <QApplication>
#include <QBuffer>
#include <QFile>
#include <QInputMethodEvent>
#include <QMenu>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <vector>

// Exercise the exact GUI and local core transport against a deterministic
// virtual-monitor frame. Runs on a macOS runner without accessibility access.
int main(int argc, char** argv) {
    QApplication app(argc,argv);
    app.setQuitOnLastWindowClosed(false);
#ifdef Q_OS_MAC
    // Encoder output from two 64x64 solid RGB frames on Windows. The second
    // access unit has no parameter sets and uses the existing decoder session.
    MacDisplayVideo decoder;
    std::vector<std::string> videoSamples;
    for (const QString name : {QString("solid-idr.h264"),QString("solid-p.h264")}) {
        QFile fixture(QStringLiteral(DISPLAY_FIXTURES)+"/"+name);
        QImage decoded;
        if (!fixture.open(QFile::ReadOnly) || !decoder.decode(fixture.readAll(),decoded) ||
            decoded.size()!=QSize(64,64)) return 16;
        fixture.seek(0);
        videoSamples.push_back(fixture.readAll().toStdString());
        const auto color=decoded.pixelColor(32,32);
        if (name.contains("idr") ? color.red()<180 : color.green()<180) return 17;
    }
#endif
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
    QImage half(1920,480,QImage::Format_RGB32);
    half.fill(Qt::green);
    QByteArray detail;
    QBuffer detailBuffer(&detail);
    detailBuffer.open(QIODevice::WriteOnly);
    if (!half.save(&detailBuffer,"JPEG")) return 31;
    auto strip = [&](int y) {
        std::string packet="F";
        for (int n : {1920,960,0,y,1920,480}) display_wire::append(packet,n);
        return packet+detail.toStdString();
    };
    QWidget main;
    QLineEdit editor;
    editor.show();
    main.show();
    auto* viewer = new ExtendedDisplayWindow(path,nullptr);
    auto* second = new ExtendedDisplayWindow(path,nullptr);
    second->setGeometry(35,45,360,240);
    second->show();
    viewer->resize(400,300);
    viewer->show();
    viewer->activateWindow();
    bool opened=false, rendered=false, pressed=false, released=false, typed=false;
    const QRect secondGeometry = second->geometry();
    main.close();
    if (!second->isVisible() || second->isFullScreen() || second->geometry()!=secondGeometry) return 9;
    uint32_t firstId = 0, secondId = 0;
    const auto* firstChoices = viewer->findChild<QActionGroup*>();
    const auto* secondChoices = second->findChild<QActionGroup*>();
    if (!firstChoices || !secondChoices || !firstChoices->checkedAction() || !secondChoices->checkedAction()) return 12;
    QMenu* macModes = nullptr;
    for (auto* menu : viewer->findChildren<QMenu*>())
        if (menu->title()=="Mac display modes") macModes=menu;
    if (!macModes) return 25;
    QMetaObject::invokeMethod(macModes,"aboutToShow");
    QAction* automatic = firstChoices->checkedAction();
    QAction* fixed = nullptr;
    QAction* macFixed = nullptr;
    for (auto* action : firstChoices->actions()) {
        const QSize mode=action->data().toSize();
        if (mode.width()>2560 || mode.height()>1440) return 22;
        if (mode==QSize(2560,1440)) fixed=action;
        if (mode==QSize(1512,982) && macModes->actions().contains(action)) macFixed=action;
    }
    if (!fixed || !macFixed) return 13;
#ifdef Q_OS_MAC
    bool secondVideoSent=false;
    auto videoPacket=[](int flags,const std::string& bytes) {
        std::string packet="H";
        packet.push_back(char(flags));
        display_wire::append(packet,128);
        display_wire::append(packet,128);
        return packet+bytes;
    };
#endif
    bool usingSystem=false, systemClicked=false;
    bool firstClosed = false, secondUpdated = false, fixedRequested = false, backToAuto = false;
    bool previewed=false, refined=false, resized=false;
    bool landscapeCapped=false;
    bool macRequested=false, watchingInput=false, hostPressed=false, hostReleased=false, waitingForLocal=false;
    int hostWheelPackets=0;
    bool checkingDeactivation=false, dragPressed=false, dragCancelled=false;
    auto scroll=[&](QPoint at,QPoint angle,QPoint pixels) {
        QWheelEvent event(at,viewer->mapToGlobal(at),pixels,angle,Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(viewer,&event);
    };
    auto tryUnselectedInput=[&] {
        QKeyEvent key(QEvent::KeyPress,Qt::Key_B,Qt::NoModifier,"b");
        QApplication::sendEvent(viewer,&key);
        QKeyEvent functionKey(QEvent::KeyPress,Qt::Key_F1,Qt::NoModifier);
        QApplication::sendEvent(viewer,&functionKey);
        QKeyEvent shortcut(QEvent::ShortcutOverride,Qt::Key_B,Qt::ControlModifier);
        shortcut.ignore();
        QApplication::sendEvent(viewer,&shortcut);
        QInputMethodEvent ime;
        ime.setCommitString(QStringLiteral("中"));
        QApplication::sendEvent(viewer,&ime);
        if (shortcut.isAccepted() || viewer->testAttribute(Qt::WA_InputMethodEnabled))
            app.exit(40);
    };
    std::string route("UL\0\0\0\0",6);
    bool negotiatedRoute=false;
    int refineStep=0;
    QTimer timer;
    QObject::connect(&timer,&QTimer::timeout,[&]{
        core.poll([&](uint32_t id, const std::string& packet){
            std::string m=packet;
            if (id==firstId && packet.size()>6 && packet.front()=='U') {
                if (packet.compare(0,6,route)!=0) { app.exit(38); return; }
                m=packet.substr(6);
            } else if (id==firstId && negotiatedRoute && m!="W?" && std::string("MKTRW").find(m.front())!=std::string::npos) {
                app.exit(39); return;
            }
            if (m=="O" && !firstId) firstId=id;
            if (id!=firstId) {
                if (m=="O") {
                    secondId=id;
#ifdef Q_OS_MAC
                    const auto& first=videoSamples.front();
                    core.reply(id,videoPacket(1,first.substr(0,20)));
                    core.reply(id,videoPacket(2,first.substr(20)));
#else
                    core.reply(id,preview);
#endif
                }
                if (m=="P") {
                    const QImage image=second->grab().toImage();
                    const auto color=image.pixelColor(image.width()/2,image.height()/2);
#ifdef Q_OS_MAC
                    if (!secondVideoSent) {
                        if (color.red()<180) { app.exit(20); return; }
                        core.reply(id,videoPacket(3,videoSamples.back()));
                        secondVideoSent=true;
                        return;
                    }
                    if (color.green()<180) { app.exit(21); return; }
#else
                    if (color.blue()<200) { app.exit(10); return; }
#endif
                    if (firstClosed) { secondUpdated=true; second->close(); }
                    else core.reply(id,"N");
                }
                if (m=="C") app.exit(secondUpdated && opened && rendered && pressed && released && typed && resized ? 0 : 11);
                return;
            }
            if (m[0]=='K' || (m.size()==3 && m[0]=='T' &&
                (display_wire::word(&m[1])=='b' || display_wire::word(&m[1])==0x4e2d))) {
                app.exit(41); return;
            }
            if (m=="O") { opened=true; core.reply(id,"N"); }
            else if (m=="U?") { negotiatedRoute=true; core.reply(id,route); }
            else if (m=="W?") core.reply(id,"W+");
            else if (m=="watch-input") { watchingInput=true; core.reply(id,"local-input"); }
            else if (m.size()==5 && m[0]=='S') {
                QSize requested(display_wire::word(m.data()+1), display_wire::word(m.data()+3));
                core.reply(id,"A");
                if (typed && !fixedRequested) {
                    if (requested!=QSize(2560,1440) || !fixed->isChecked()) { app.exit(14); return; }
                    fixedRequested=true;
                    viewer->resize(500,350);
                    QTimer::singleShot(600,viewer,[&] {
                        if (!secondChoices->checkedAction()->data().toSize().isEmpty()) { app.exit(15); return; }
                        backToAuto=true;
                        automatic->trigger();
                    });
                } else if (fixedRequested && !resized) {
                    if (!backToAuto || requested!=viewer->size()*viewer->devicePixelRatioF()) { app.exit(7); return; }
                    resized=true;
                    viewer->resize(3000,2000);
                } else if (resized && !landscapeCapped) {
                    if (requested!=QSize(2160,1440)) { app.exit(23); return; }
                    landscapeCapped=true;
                    viewer->resize(2000,3000);
                } else if (landscapeCapped && !macRequested) {
                    if (requested!=QSize(1440,2160)) { app.exit(24); return; }
                    macRequested=true;
                    macFixed->trigger();
                } else if (macRequested) {
                    QMetaObject::invokeMethod(macModes,"aboutToShow");
                    if (requested!=QSize(1512,982) || !firstChoices->checkedAction() ||
                        firstChoices->checkedAction()->data().toSize()!=requested) { app.exit(26); return; }
                    viewer->close();
                }
            }
            else if (m=="P" && !previewed) { previewed=true; core.reply(id,preview); }
            else if (m=="P" && !refined) {
                auto pixels = viewer->grab().toImage();
                const auto top=pixels.pixelColor(pixels.width()/2,pixels.height()/3);
                const auto bottom=pixels.pixelColor(pixels.width()/2,pixels.height()*2/3);
                if (refineStep<3 && (top.blue()<200 || bottom.blue()<200)) { app.exit(8); return; }
                switch (refineStep++) {
                    case 0: core.reply(id,strip(0)); break;
                    case 1: core.reply(id,"N"); break;
                    case 2: core.reply(id,strip(480)); break;
                    default:
                        if (top.green()<200 || bottom.green()<200) { app.exit(32); return; }
                        refined=true;
                        core.reply(id,frame);
                }
            }
            else if (m=="P" && !rendered) {
                auto pixels = viewer->grab().toImage();
                if (pixels.pixelColor(pixels.width()/2,pixels.height()/2).red()<200 ||
                    pixels.pixelColor(2,pixels.height()-2).red()>25 ||
                    pixels.pixelColor(pixels.width()/4,pixels.height()/2).green()<200) { app.exit(3); return; }
                rendered=true;
                if (!viewer->testAttribute(Qt::WA_ShowWithoutActivating)) { app.exit(42); return; }
                tryUnselectedInput();
                QPointF center(200,150);
                QMouseEvent press(QEvent::MouseButtonPress,center,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease,center,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
                QApplication::sendEvent(viewer,&press);
                QApplication::sendEvent(viewer,&release);
                QKeyEvent key(QEvent::KeyPress,Qt::Key_X,Qt::NoModifier,"x");
                QApplication::sendEvent(viewer,&key);
                core.reply(id,"N");
            }
            else if (!usingSystem && m.size()==6 && m[0]=='M') {
                if (std::abs(int(display_wire::word(&m[1]))-32768)>400 ||
                    std::abs(int(display_wire::word(&m[3]))-32768)>400) { app.exit(4); return; }
                if (m[5]==1) pressed=true;
                if (m[5]==0 && pressed) released=true;
            }
            else if (m.size()==3 && m[0]=='T' && display_wire::word(&m[1])=='x') {
                if (!pressed || !released || !watchingInput) { app.exit(33); return; }
                route[1]='H'; ++route[5];
                core.reply(id,route);
                core.reply(id,"host-input");
                usingSystem=true;
            }
            else if (usingSystem && m=="R" && !hostPressed) {
                // Hover scroll before clicking, including fractional pixel-only input.
                scroll({200,150},{0,-120},{});
                for (int i=0;i<4;++i) scroll({200,150},{},{10,0});
                scroll({2,2},{0,120},{}); // letterbox
                tryUnselectedInput();
                // A forwarded click can disagree with the physical Mac button mask.
                QMouseEvent click(QEvent::MouseButtonPress,QPointF(200,150),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease,QPointF(200,150),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                QApplication::sendEvent(viewer,&click);
                QApplication::sendEvent(viewer,&release);
                QKeyEvent key(QEvent::KeyPress,Qt::Key_Y,Qt::NoModifier,"y");
                QApplication::sendEvent(viewer,&key);
                hostPressed=true;
            }
            else if (m.size()==9 && m[0]=='W') {
                if (std::abs(int(display_wire::word(m.data()+1))-32768)>400 ||
                    std::abs(int(display_wire::word(m.data()+3))-32768)>400) { app.exit(34); return; }
                const int dx=int16_t(display_wire::word(m.data()+5)),dy=int16_t(display_wire::word(m.data()+7));
                if (hostWheelPackets==0 ? (dx!=0 || dy!=-120) : (dx!=120 || dy!=0)) { app.exit(35); return; }
                ++hostWheelPackets;
            }
            else if (checkingDeactivation && m.size()==6 && m[0]=='M') {
                if (dragPressed || m[5]!=1) { app.exit(36); return; }
                dragPressed=true;
            }
            else if (checkingDeactivation && m=="R" && dragPressed) dragCancelled=true;
            else if (usingSystem && m.size()==6 && m[0]=='M') {
                if (m[5]==1) systemClicked=true;
                if (m[5]==0 && systemClicked) hostReleased=true;
            }
            else if (usingSystem && m.size()==3 && m[0]=='T' && display_wire::word(&m[1])=='y') {
                if (!hostReleased || hostWheelPackets!=2) { app.exit(19); return; }
                route[1]='L'; ++route[5];
                core.reply(id,route);
                core.reply(id,"local-input");
                waitingForLocal=true;
            }
            else if (waitingForLocal && m=="R") {
                waitingForLocal=false;
                checkingDeactivation=true;
                QMouseEvent down(QEvent::MouseButtonPress,QPointF(200,150),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                QApplication::sendEvent(viewer,&down);
                QEvent deactivate(QEvent::WindowDeactivate);
                QApplication::sendEvent(viewer,&deactivate);
                QMouseEvent up(QEvent::MouseButtonRelease,QPointF(210,150),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
                QApplication::sendEvent(viewer,&up);
                QMouseEvent hover(QEvent::MouseMove,QPointF(220,150),Qt::NoButton,Qt::NoButton,Qt::NoModifier);
                QApplication::sendEvent(viewer,&hover);
                QTimer::singleShot(30,viewer,[&] {
                    tryUnselectedInput();
                    QMouseEvent margin(QEvent::MouseButtonPress,QPointF(2,2),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                    QApplication::sendEvent(viewer,&margin);
                    tryUnselectedInput();
                    checkingDeactivation=false;
                    QMouseEvent click(QEvent::MouseButtonPress,QPointF(200,150),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                    QMouseEvent release(QEvent::MouseButtonRelease,QPointF(200,150),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
                    QApplication::sendEvent(viewer,&click);
                    QApplication::sendEvent(viewer,&release);
                    QKeyEvent key(QEvent::KeyPress,Qt::Key_Z,Qt::NoModifier,"z");
                    QApplication::sendEvent(viewer,&key);
                });
            }
            else if (m.size()==3 && m[0]=='T' && display_wire::word(&m[1])=='z') {
                if (!dragCancelled) { app.exit(37); return; }
                QApplication::setActiveWindow(&editor);
                editor.setFocus();
                scroll({200,150},{},{0,5});
                tryUnselectedInput();
                if (QApplication::focusWidget()!=&editor) { app.exit(43); return; }
                QKeyEvent edit(QEvent::KeyPress,Qt::Key_A,Qt::NoModifier,"a");
                QApplication::sendEvent(QApplication::focusWidget(),&edit);
                if (editor.text()!="a") { app.exit(44); return; }
                typed=true;
                fixed->trigger();
            }
            else if (m=="C") {
                std::printf("viewer open=%d rendered=%d click=%d release=%d text=%d close=1\n",
                            opened,rendered,pressed,released,typed);
                firstClosed=true;
                if (!secondId || !second->isVisible() || second->geometry()!=secondGeometry) app.exit(5);
            }
        });
    });
    timer.start(5);
    QTimer::singleShot(10000,&app,[&]{app.exit(6);});
    return app.exec();
}
