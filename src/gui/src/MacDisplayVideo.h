// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QByteArray>
#include <QImage>
#include <memory>

class MacDisplayVideo {
public:
    MacDisplayVideo();
    ~MacDisplayVideo();
    bool decode(const QByteArray& annexB, QImage& image);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
