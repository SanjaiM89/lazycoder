#pragma once
#include <QIcon>
#include <QString>

// Inline SVG icon set (activity bar, sidebar). No icon-font dependency;
// rendered via QtSvg so they work everywhere including minimal containers.
QIcon iconFor(const QString &name);
