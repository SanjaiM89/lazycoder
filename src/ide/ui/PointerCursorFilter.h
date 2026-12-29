#pragma once

#include <QApplication>
#include <QObject>

class QWidget;

// One app-wide cursor policy: every widget the user can click shows a pointing
// hand. Setting it per call site meant only 9 of 81 button/tool-button sites
// assigned a cursor, so most controls kept the arrow while hovered. A single
// event filter covers them all, including widgets created later (list rows,
// tree items, tab bars, menu items).
class PointerCursorFilter final : public QObject {
public:
    explicit PointerCursorFilter(QObject *parent = nullptr) : QObject(parent) {}

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    // Whether a widget is user-clickable.
    static bool isClickable(const QObject *o);

public:
    // Apply the policy to a single widget (O(1), used per event).
    void applyToOne(QWidget *w);
    // Apply the policy to a widget and its existing children (one-shot seeding).
    void applyTo(QWidget *w);
    bool m_applying = false; // re-entrancy guard for ChildAdded
};

// Installs the filter on the application exactly once.
void installPointerCursorFilter(QApplication *app);
