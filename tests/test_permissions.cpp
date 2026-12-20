#include "core/permissions.h"

#include <QtTest>

using namespace lazycoder;

class TestPermissions : public QObject {
  Q_OBJECT
private slots:
  void foldsGatesIntoPresets()
  {
    QVERIFY(presetForAccess(true, false, false) == PermissionPreset::ReadOnly);
    QVERIFY(presetForAccess(true, true, false) == PermissionPreset::WorkspaceWrite);
    QVERIFY(presetForAccess(true, true, true) == PermissionPreset::FullAccess);
    // Any combination no preset describes stays Custom: the UI must never
    // claim a level the gates do not grant.
    QVERIFY(presetForAccess(false, false, false) == PermissionPreset::Custom);
    QVERIFY(presetForAccess(false, true, false) == PermissionPreset::Custom);
    QVERIFY(presetForAccess(true, false, true) == PermissionPreset::Custom);
    QVERIFY(presetForAccess(false, false, true) == PermissionPreset::Custom);
  }

  void presetsRoundTrip()
  {
    for (PermissionPreset preset : selectablePresets()) {
      const PermissionAccess access = accessForPreset(preset);
      QVERIFY2(presetForAccess(access) == preset, qPrintable(presetId(preset)));
    }
    QVERIFY(!selectablePresets().contains(PermissionPreset::Custom));
    QCOMPARE(selectablePresets().size(), 3);
  }

  void idsLabelsAndRisk()
  {
    QCOMPARE(presetId(PermissionPreset::ReadOnly), QStringLiteral("read-only"));
    QCOMPARE(presetId(PermissionPreset::WorkspaceWrite), QStringLiteral("workspace-write"));
    QCOMPARE(presetId(PermissionPreset::FullAccess), QStringLiteral("danger-full-access"));
    QCOMPARE(presetId(PermissionPreset::Custom), QStringLiteral("custom"));
    QCOMPARE(presetLabel(PermissionPreset::ReadOnly), QStringLiteral("Read only"));
    QCOMPARE(presetLabel(PermissionPreset::FullAccess), QStringLiteral("Full access"));
    QVERIFY(!presetDescription(PermissionPreset::Custom).isEmpty());
    QVERIFY(presetNeedsConfirmation(PermissionPreset::FullAccess));
    QVERIFY(!presetNeedsConfirmation(PermissionPreset::WorkspaceWrite));
    QVERIFY(!presetNeedsConfirmation(PermissionPreset::ReadOnly));
  }
};

QTEST_MAIN(TestPermissions)
#include "test_permissions.moc"
