#include "core/settings.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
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

  // A fresh profile has no config dir yet; vault creation must create it
  // instead of failing (which made the CLI ask for a master password on
  // every launch).
  void vaultCreationMakesMissingDirectories()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.path() + QStringLiteral("/fresh/profile/secrets.json");
    SecretStore::setVaultPrompt([](bool, const QString &, QString *out) {
      *out = QStringLiteral("correct-horse-9");
      return true;
    });
    QVERIFY(SecretStore::createVault(file, QStringLiteral("correct-horse-9")));
    QVERIFY(SecretStore::vaultExists(file));
    QVERIFY(QFileInfo::exists(dir.path() + QStringLiteral("/fresh/profile/keychain.vault")));
  }

  // CLI first-run gate: fresh profile creates the vault, continues unlocked,
  // and a later process unlocks the existing vault instead of asking to
  // create a new master password.
  void freshProfileCreateThenRestartUnlocksExistingVault()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.path() + QStringLiteral("/fresh/profile/secrets.json");
    int creates = 0;
    int unlocks = 0;
    SecretStore::setVaultPrompt([&](bool create, const QString &, QString *out) {
      if (create) {
        ++creates;
        *out = QStringLiteral("first-run-password");
      } else {
        ++unlocks;
        *out = QStringLiteral("first-run-password");
      }
      return true;
    });
    QVERIFY(SecretStore::createVaultWithPrompt(file));
    QVERIFY(SecretStore::vaultUnlocked(file)); // continues in the same process
    QCOMPARE(creates, 1);

    // Simulated relaunch: drop in-memory state and the device remember token
    // so the vault must be unlocked with the existing master password.
    SecretStore::lockVault(file, true);
    const QJsonObject loaded = SecretStore::load(file);
    QVERIFY(loaded.isEmpty()); // no secrets yet, but the unlock must succeed
    QVERIFY(SecretStore::vaultUnlocked(file));
    QCOMPARE(creates, 1);
    QCOMPARE(unlocks, 1);
    SecretStore::setVaultPrompt(nullptr);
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

  // 14-day remembered unlock: after a password unlock, later loads skip
  // the prompt until the window expires or the remember token is cleared.
  void rememberedUnlockSkipsPromptUntilClearedOrExpired()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.path() + QStringLiteral("/secrets.json");
    int prompts = 0;
    SecretStore::setVaultPrompt([&prompts](bool, const QString &, QString *out) {
      ++prompts;
      *out = QStringLiteral("remember-me-42");
      return true;
    });
    SecretStore::put(QStringLiteral("apiKey"), QStringLiteral("sk-remember"), file);
    QCOMPARE(prompts, 1); // create prompt
    QVERIFY(SecretStore::rememberedUnlockExpiryMs(file) > QDateTime::currentMSecsSinceEpoch());

    // Simulated restart that keeps the remembered token: no prompt.
    SecretStore::lockVault(file, false);
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QStringLiteral("sk-remember"));
    QCOMPARE(prompts, 1);

    // Clearing the remembered unlock forces the prompt again.
    SecretStore::clearRememberedUnlock(file);
    SecretStore::lockVault(file, false);
    QCOMPARE(SecretStore::rememberedUnlockExpiryMs(file), qint64(0));
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QStringLiteral("sk-remember"));
    QCOMPARE(prompts, 2);

    // An aged-out remember token (15 days old) is rejected and re-asked.
    const QString rememberPath = dir.path() + QStringLiteral("/keychain-remember.json");
    QFile remember(rememberPath);
    QVERIFY(remember.open(QIODevice::ReadOnly));
    QJsonObject rememberObj = QJsonDocument::fromJson(remember.readAll()).object();
    remember.close();
    QVERIFY(!rememberObj.isEmpty());
    rememberObj[QStringLiteral("createdAt")] =
        double(QDateTime::currentMSecsSinceEpoch() - 15LL * 24 * 3600 * 1000);
    QVERIFY(remember.open(QIODevice::WriteOnly | QIODevice::Truncate));
    remember.write(QJsonDocument(rememberObj).toJson(QJsonDocument::Compact));
    remember.close();
    SecretStore::lockVault(file, false);
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QStringLiteral("sk-remember"));
    QCOMPARE(prompts, 3);
    SecretStore::setVaultPrompt(nullptr);
  }

  // Forgot-password reset: the website token wraps the DEK, so proving
  // the token sets a new master password without losing secrets.
  void websiteTokenResetsForgottenPassword()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.path() + QStringLiteral("/secrets.json");
    QString promptPassword = QStringLiteral("original-pass-7");
    SecretStore::setVaultPrompt([&promptPassword](bool, const QString &, QString *out) {
      *out = promptPassword;
      return true;
    });
    SecretStore::put(QStringLiteral("apiKey"), QStringLiteral("sk-keep-me"), file);
    SecretStore::put(QStringLiteral("websiteToken"), QStringLiteral("login-token-xyz"), file);
    QVERIFY(SecretStore::vaultHasWebsiteTokenReset(file));

    SecretStore::lockVault(file); // also drops the remembered unlock
    QVERIFY(!SecretStore::resetVaultPasswordWithWebsiteToken(
        file, QStringLiteral("wrong-token"), QStringLiteral("brand-new-pass-9")));
    QVERIFY(!SecretStore::vaultUnlocked(file));
    QVERIFY(SecretStore::resetVaultPasswordWithWebsiteToken(
        file, QStringLiteral("login-token-xyz"), QStringLiteral("brand-new-pass-9")));
    QVERIFY(SecretStore::vaultUnlocked(file));
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QStringLiteral("sk-keep-me"));

    // New password works, the old one does not.
    SecretStore::lockVault(file);
    promptPassword = QStringLiteral("brand-new-pass-9");
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QStringLiteral("sk-keep-me"));
    SecretStore::lockVault(file);
    promptPassword = QStringLiteral("original-pass-7");
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QString());
    QVERIFY(!SecretStore::vaultUnlocked(file));

    // Removing the website token removes the reset path.
    promptPassword = QStringLiteral("brand-new-pass-9");
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QStringLiteral("sk-keep-me"));
    SecretStore::put(QStringLiteral("websiteToken"), QString(), file);
    QVERIFY(!SecretStore::vaultHasWebsiteTokenReset(file));
    SecretStore::setVaultPrompt(nullptr);
  }

  // v1 envelopes (password-derived keys, no DEK wrap) migrate to v2 on
  // first successful unlock without touching the ciphertext.
  void v1VaultMigratesToWrappedDek()
  {
    const auto hmacSha256 = [](const QByteArray &key, const QByteArray &data) {
      QByteArray k = key.size() > 64 ? QCryptographicHash::hash(key, QCryptographicHash::Sha256)
                                     : key;
      QByteArray ipad(64, '\0');
      QByteArray opad(64, '\0');
      for (int i = 0; i < k.size(); ++i) {
        ipad[i] = char(k.at(i) ^ 0x36);
        opad[i] = char(k.at(i) ^ 0x5c);
      }
      for (int i = k.size(); i < 64; ++i) {
        ipad[i] = char(0 ^ 0x36);
        opad[i] = char(0 ^ 0x5c);
      }
      const QByteArray inner =
          QCryptographicHash::hash(ipad + data, QCryptographicHash::Sha256);
      return QCryptographicHash::hash(opad + inner, QCryptographicHash::Sha256);
    };
    const auto pbkdf2 = [&](const QByteArray &password, const QByteArray &salt, int iterations) {
      QByteArray block = salt + QByteArrayLiteral("\x00\x00\x00\x01");
      QByteArray u = hmacSha256(password, block);
      QByteArray result = u;
      for (int i = 1; i < iterations; ++i) {
        u = hmacSha256(password, u);
        for (int j = 0; j < result.size(); ++j) result[j] = char(result.at(j) ^ u.at(j));
      }
      return result;
    };

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.path() + QStringLiteral("/secrets.json");
    const QString password = QStringLiteral("legacy-pass-5");
    const QByteArray salt = QByteArrayLiteral("0123456789abcdef");
    const QByteArray nonce = QByteArrayLiteral("nonce1234567");
    const int iterations = 100000;
    const QByteArray master = pbkdf2(password.toUtf8(), salt, iterations);
    const QByteArray encKey = hmacSha256(master, QByteArrayLiteral("lazy-vault-enc"));
    const QByteArray macKey = hmacSha256(master, QByteArrayLiteral("lazy-vault-mac"));
    const QJsonObject secrets{{QStringLiteral("apiKey"), QStringLiteral("sk-v1-key")}};
    const QByteArray plain = QJsonDocument(secrets).toJson(QJsonDocument::Compact);
    const QByteArray cipher = SecretStore::chacha20Xor(encKey, nonce, 1, plain);
    QByteArray macMsg(QStringLiteral("LAZYVAULT1").toUtf8());
    macMsg += salt;
    macMsg += nonce;
    macMsg += QByteArray::number(iterations);
    macMsg += cipher;
    const QByteArray mac = hmacSha256(macKey, macMsg);
    const QJsonObject envelope{
        {QStringLiteral("magic"), QStringLiteral("LAZYVAULT1")},
        {QStringLiteral("iterations"), iterations},
        {QStringLiteral("salt"), QString::fromLatin1(salt.toBase64())},
        {QStringLiteral("nonce"), QString::fromLatin1(nonce.toBase64())},
        {QStringLiteral("ciphertext"), QString::fromLatin1(cipher.toBase64())},
        {QStringLiteral("mac"), QString::fromLatin1(mac.toBase64())}};
    QFile vault(dir.path() + QStringLiteral("/keychain.vault"));
    QVERIFY(vault.open(QIODevice::WriteOnly));
    vault.write(QJsonDocument(envelope).toJson(QJsonDocument::Compact));
    vault.close();

    SecretStore::setVaultPrompt([password](bool, const QString &, QString *out) {
      *out = password;
      return true;
    });
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QStringLiteral("sk-v1-key"));
    // Envelope gained the DEK wrap object; ciphertext unchanged.
    QVERIFY(vault.open(QIODevice::ReadOnly));
    const QJsonObject migrated = QJsonDocument::fromJson(vault.readAll()).object();
    vault.close();
    QVERIFY(!migrated.value(QStringLiteral("dek")).toObject().isEmpty());
    QCOMPARE(migrated.value(QStringLiteral("ciphertext")).toString(),
             envelope.value(QStringLiteral("ciphertext")).toString());

    SecretStore::lockVault(file, false); // remembered token keeps this prompt-free
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QStringLiteral("sk-v1-key"));
    SecretStore::setVaultPrompt(nullptr);
  }

  // Erase hatch: a locked-out vault can be wiped and recreated fresh.
  void eraseVaultAllowsFreshCreate()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.path() + QStringLiteral("/secrets.json");
    SecretStore::setVaultPrompt([](bool, const QString &, QString *out) {
      *out = QStringLiteral("erase-me-pass-1");
      return true;
    });
    SecretStore::put(QStringLiteral("apiKey"), QStringLiteral("sk-gone"), file);
    QVERIFY(SecretStore::vaultExists(file));
    SecretStore::lockVault(file);
    SecretStore::eraseVault(file);
    QVERIFY(!SecretStore::vaultExists(file));
    QCOMPARE(SecretStore::rememberedUnlockExpiryMs(file), qint64(0));

    QVERIFY(SecretStore::createVault(file, QStringLiteral("fresh-start-2")));
    QVERIFY(SecretStore::vaultUnlocked(file));
    SecretStore::put(QStringLiteral("apiKey"), QStringLiteral("sk-new"), file);
    QCOMPARE(SecretStore::get(QStringLiteral("apiKey"), file), QStringLiteral("sk-new"));
    SecretStore::setVaultPrompt(nullptr);
  }
};

QTEST_MAIN(TestVault)
#include "test_vault.moc"
