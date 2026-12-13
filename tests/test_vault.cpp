#include "core/settings.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace lazycoder;

class TestVault : public QObject {
  Q_OBJECT
private slots:
  void chacha20Vector()
  {
    // RFC 8433 Appendix A.1 test vector #1 (zero key/nonce, counter 0):
    // first keystream block starts 76b8e0ad a0f13d90 405d6ae5 5386bd28.
    const QByteArray ks = SecretStore::chacha20Xor(QByteArray(32, '\0'), QByteArray(12, '\0'), 0,
                                                   QByteArray(64, '\0'));
    QCOMPARE(ks.left(16).toHex(), QByteArrayLiteral("76b8e0ada0f13d90405d6ae55386bd28"));
    // Round-trip: encrypting twice restores the plaintext.
    const QByteArray key(32, '\x01');
    const QByteArray nonce(12, '\x02');
    const QByteArray plain = QByteArrayLiteral("hello keychain world");
    const QByteArray cipher = SecretStore::chacha20Xor(key, nonce, 1, plain);
    QVERIFY(cipher != plain);
    QCOMPARE(SecretStore::chacha20Xor(key, nonce, 1, cipher), plain);
  }

  void vaultRoundTripAndTamper()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.path() + QStringLiteral("/secrets.json");

    SecretStore::setVaultPrompt([](bool, const QString &, QString *out) {
      *out = QStringLiteral("correct-horse-9");
      return true;
    });
    SecretStore::put(QStringLiteral("apiKey"), QStringLiteral("sk-secret-1"), file);
    QVERIFY(SecretStore::vaultExists(file)); // first save created the vault
    QVERIFY(SecretStore::vaultUnlocked(file));
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QStringLiteral("sk-secret-1"));

    SecretStore::lockVault(file);
    QVERIFY(!SecretStore::vaultUnlocked(file));
    // Unlock prompts again and restores access.
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QStringLiteral("sk-secret-1"));

    // Wrong password: unlock attempts fail closed (empty result, still locked).
    SecretStore::setVaultPrompt([](bool, const QString &, QString *out) {
      *out = QStringLiteral("wrong-password");
      return true;
    });
    SecretStore::lockVault(file);
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QString());
    QVERIFY(!SecretStore::vaultUnlocked(file));

    // Tampered ciphertext: MAC verification rejects it even with the right password.
    SecretStore::setVaultPrompt([](bool, const QString &, QString *out) {
      *out = QStringLiteral("correct-horse-9");
      return true;
    });
    const QString vaultPath = dir.path() + QStringLiteral("/keychain.vault");
    QFile vault(vaultPath);
    QVERIFY(vault.open(QIODevice::ReadOnly));
    QByteArray bytes = vault.readAll();
    vault.close();
    bytes[bytes.size() / 2] = char(bytes.at(bytes.size() / 2) ^ 0x01);
    QVERIFY(vault.open(QIODevice::WriteOnly | QIODevice::Truncate));
    vault.write(bytes);
    vault.close();
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QString());
    QVERIFY(!SecretStore::vaultUnlocked(file));

    SecretStore::setVaultPrompt(nullptr);
  }

  void legacyFallbackWithoutPrompt()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.path() + QStringLiteral("/secrets.json");
    SecretStore::setVaultPrompt(nullptr);
    SecretStore::put(QStringLiteral("k"), QStringLiteral("v1"), file);
    QVERIFY(!SecretStore::vaultExists(file));
    QCOMPARE(SecretStore::get(QStringLiteral("k"), file), QStringLiteral("v1"));
  }
};

QTEST_MAIN(TestVault)
#include "test_vault.moc"
