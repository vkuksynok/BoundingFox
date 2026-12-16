#pragma once

#include <QMainWindow>
#include <memory>

std::unique_ptr<QMainWindow> createEditor(const QString &path = { });
