#pragma once

#include <QProxyStyle>

// Supplies the tab close-button glyph.
//
// QTabWidget::setTabsClosable(true) asks the style for SP_TitleBarCloseButton.
// As soon as the application stylesheet styles QTabBar::close-button (to give
// it a transparent background and a hover colour) the stylesheet engine takes
// over drawing that sub-control and, with no `image:` declared, falls back to
// the base style pixmap - a white filled rectangle. Hovering then produced a
// white artifact instead of a close icon.
//
// Overriding standardIcon() is the one supported way to give every tab close
// button a real glyph in every theme, without fighting the stylesheet.
class CloseIconStyle : public QProxyStyle {
public:
    explicit CloseIconStyle(QStyle *base, QColor normal, QColor hover);

    QIcon standardIcon(StandardPixmap which, const QStyleOption *option,
                       const QWidget *widget = nullptr) const override;

    // The same glyph in the hover colour, used by tab context menus.
    QIcon closeIcon() const;

private:
    QColor m_normal;
    QColor m_hover;
};
