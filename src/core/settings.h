// Settings compatible with the Electron app's settings.json schema: unknown
// keys survive a load/save round trip so the two apps can share one profile
// directory during migration. Secrets live in a separate owner-only file.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace lazycoder {

class AppSettings {
public:
  AppSettings();

  static AppSettings load(const QString &file);
  bool save(const QString &file) const;
  void sanitize(); // settings.js update() rules, applied on load

  // Appearance
  // Two themes only: charcoal-dark (default) and charcoal-light.
  QString theme = QStringLiteral("charcoal-dark");
  int fontSize = 13;
  QString uiDensity = QStringLiteral("comfortable");
  // Activity timeline grouping: "detailed" (shell/edit stand alone, reads/
  // searches/thoughts group) or "compact" (everything groups, collapsed).
  QString timelineDetail = QStringLiteral("detailed");
  bool animations = true;
  QString language = QStringLiteral("en");
  // Home background: managed filename under backgrounds/ (empty = built-in),
  // overlay darkness percentage, and whether Welcome hides its heading and
  // suggestion cards to focus on the prompt over the image.
  QString backgroundImage;
  int backgroundDim = 45;
  int backgroundBlur = 60;
  bool backgroundFocused = true;
  // Whole-window custom appearance wallpaper: absolute path to a file copied
  // into the app data folder (empty = normal charcoal themes).
  QString customBackground;
  // AI background generation: an explicit OpenAI-compatible Images API model
  // (never falls back to the chat model), optional endpoint override (empty
  // = the Model endpoint above), and the prompt drafted in Settings.
  QString backgroundImageModel = QStringLiteral("gpt-image-1");
  QString backgroundImageBaseUrl;
  QString backgroundImagePrompt;

  // Model endpoint (default: LazyCode OpenAI-compatible gateway, free unlimited model)
  QString baseUrl = QStringLiteral("https://chat.lazyconverter.space/v1");
  QString model = QStringLiteral("deepseek-v4.1-flash-1214-free");
  double temperature = 0.7;
  int maxTokens = 0; // 0 = unlimited (omit max_tokens cap in OpenAI-compatible requests)
  QString systemPrompt;
  bool workspaceInstructions = true; // AGENTS.md/rules chain injection
  bool readBeforeEdit = true; // fs observation guard for write/edit tools
  bool memoryBank = false; // explicit project memory (memory_save/recall tools + prompt index)
  bool memoryPaused = false; // Settings > Memory: pause recall and learning without deleting facts
  QStringList memoryDisabledProjects; // Settings > Memory: project roots where memory is off
  // Ordered shell-command rules (Kilo permissions subset): each entry
  // {pattern (wildcard), action: allow|ask|deny}; last match wins. Built-in
  // read-only prefixes auto-allow when no user rule matches. Empty = builtin only.
  QJsonArray commandRules;
  // Post-edit hooks (Kilo format/diagnostics subset): extension ->
  // formatter command template ($FILE substituted), run after writes;
  // project check commands whose output lines mentioning the edited
  // file are appended to the tool result. Empty = off.
  QJsonObject formatCommands;
  QStringList diagnoseCommands;
  QString reasoningEffort = QStringLiteral("auto");
  QStringList recentModels;
  // Composer model picker favourites: "provider/model" keys.
  QStringList favoriteModels;
  // Team Mode custom roles (UI/saving only); persisted alongside the rest.
  QJsonArray teamRoles;
  bool teamAskBeforeCreatingRole = false;
  QString teamMemoryProvider = QStringLiteral("off");
  QString teamMemoryBaseUrl = QStringLiteral("https://api.supermemory.ai");
  QString teamMemoryApiKey;

  // Agent
  bool enableTools = true;
  QStringList tools; // optional per-tool whitelist (Electron settings.tools); empty = all
  bool sandbox = true;
  QStringList sandboxMasks;
  QJsonObject projectScripts; // Electron projectScripts: root -> [{name, command}]
  // User-entered price per 1M tokens: model -> {input, output, cache} USD.
  // Used only when a provider does not report cost; never invented.
  QJsonObject modelPricing;
  bool subagents = true;
  int subagentDepth = 1; // max delegation depth (0 = subagents cannot delegate; DSH/Kilo default)
  int maxLiveSubagents = 5; // per-tree cap on simultaneously running children (DSH pool)
  int subagentMaxTurns = 30; // default tool-round cap per child when the definition sets none
  // Agent swarm (orchestrator fan-out). Off until enabled: every worker
  // multiplies token cost. Limits are hard caps enforced by SwarmManager.
  bool swarmEnabled = false;
  int swarmMaxConcurrent = 4; // absolute cap 16 (settings.sanitize)
  int swarmMaxDepth = 1;      // absolute cap 3
  int swarmMaxTotalAgents = 20;
  int swarmTokenBudget = 400000; // per swarm (root task)
  int swarmWorkerTimeoutSec = 600;
  bool acpHost = true;
  int maxToolRounds = 100;
  int maxGoalRounds = 8;
  int goalBlockedAfterRounds = 3; // DSH blockedAfterConsecutiveRounds default
  QString agentEngine = QStringLiteral("local");
  QString cliEngineCommand;
  // Optional explicit CLI paths for the external agent engines.
  QString claudePath;
  QString opencodePath;
  QString antigravityPath;
  QString claudeModel;
  QString opencodeModel;
  QString antigravityModel;
  // True once the user has explicitly picked a model/engine. Until then
  // the default engine (LazyCode) applies — see applyDefaultHouseModel().
  // Legacy settings without the flag are detected via their non-default
  // engine/model fields.
  bool modelChosen = false;
  void applyDefaultHouseModel();
  // Version of the Terms & Privacy the user last accepted (installer /
  // first-run gate). 0 = not yet accepted.
  int termsAcceptedVersion = 0;
  // Engine credentials live in secrets.json beside apiKey (never settings.json).
  QString claudeApiKey;
  QString opencodeApiKey;
  QString sendKey = QStringLiteral("enter");
  // Agent Skills (bundled + user + project). Disabled skills are hidden from
  // both the native and OpenCode engines.
  QStringList disabledSkills{QStringLiteral("academy-guide"), QStringLiteral("brand-guidelines"),
                             QStringLiteral("claude-api"), QStringLiteral("discernment-nudge")};
  bool skillsInitialized = true;
  int skillsInstalledVersion = 0;

  // Permissions
  bool permissionRead = true;
  bool permissionWrite = false;
  bool permissionCommands = false;
  bool notifications = false;

  // Network / proxy. "system" uses the desktop proxy, "manual" uses proxyUrl,
  // "none" is direct. Kept from the vendor profile schema.
  QString proxyMode = QStringLiteral("system");
  QString proxyUrl;
  QString proxyBypass;
  QString proxyUser;

  // Shell (defaults to the 280px sidebar width of the DeepSeek Harness frame;
  // the collapse rail is 56px there, the range is 264-420px)
  int sidebarWidth = 264;
  int contextPanelWidth = 0; // 0 = automatic percentage width
  int previewPanelWidth = 0;
  int conversationWidth = 0; // 0 = adaptive chat column; else dragged px (DeepSeek Harness width handles)
  int uiScale = 0;           // 0 = automatic (fit to the screen); else whole-UI zoom percent at startup
  // Last seen primary screen (logical geometry): the automatic UI scale is
  // resolved from this before QApplication exists.
  int screenLogicalWidth = 0;
  int screenLogicalHeight = 0;
  int dockerPanelHeight = 280;
  bool onboarded = false;
  bool signedIn = false;
  bool loginSkipped = false;
  QString lastWorkspace;
  QString updateUrl = QStringLiteral("https://lazychatapp.lazyconverter.space/updates/manifest.json");

  // Profile (empty = no display name set; identity comes from the
  // LazyCode website sign-in, never a synthetic local user)
  QString profileName;
  QString profileEmail;
  QString profilePhotoUrl; // Google profile picture from the sign-in token
  QString profileColor = QStringLiteral("#4d9c61");

  // Named secrets (links, tokens, passwords) injected into agent env.
  QJsonObject namedSecrets;
  QJsonObject mcpServers;
  // MCP tools the user chose "Always allow this tool" for (qualified names).
  QStringList mcpAlwaysAllow;

  QJsonObject raw() const { return extra_; }

private:
  QJsonObject extra_; // keys this build does not manage, preserved verbatim
};

// Secrets storage. Default: one owner-only file per secret under a
// `secrets/` directory. When an app-owned encrypted vault exists
// (`keychain.vault` next to the secrets file, master-password derived
// PBKDF2 + ChaCha20 + HMAC), load/save transparently go through it after
// unlocking via the registered password prompt.
class SecretStore {
public:
  static QJsonObject load(const QString &file);
  static bool save(const QJsonObject &secrets, const QString &file);
  static QString get(const QString &key, const QString &file);
  static void put(const QString &key, const QString &value, const QString &file);

  // App keychain (encrypted vault).
  static bool vaultExists(const QString &file);
  static bool vaultUnlocked(const QString &file);
  static bool unlockVault(const QString &file, const QString &password);
  static bool createVault(const QString &file, const QString &password);
  static bool createVaultWithPrompt(const QString &file);
  static bool changeVaultPassword(const QString &file, const QString &newPassword);
  // forgetRemembered=true (default) drops the 14-day remembered unlock,
  // so the next load asks for the master password again.
  static void lockVault(const QString &file, bool forgetRemembered = true);
  // Remembered unlock: after a successful password unlock the DEK stays
  // wrapped by a device-local key for 14 days, so launches in that
  // window skip the prompt. Expiry (ms epoch) of the current window, or
  // 0 when no remembered unlock is active.
  static qint64 rememberedUnlockExpiryMs(const QString &file);
  static void clearRememberedUnlock(const QString &file);
  // Forgot-password reset: the DEK is also wrapped by the website login
  // token, so proving the token (verified by the caller) lets the user
  // set a new master password without losing stored secrets.
  static bool vaultHasWebsiteTokenReset(const QString &file);
  // True when `websiteToken` unwraps the vault DEK (the linked token
  // itself, not an expired/rotated successor) — lets the forgot flow
  // promise a lossless reset only when one is actually possible.
  static bool vaultTokenUnwrapWorks(const QString &file, const QString &websiteToken);
  static bool resetVaultPasswordWithWebsiteToken(const QString &file, const QString &websiteToken,
                                                 const QString &newPassword);
  // Permanently delete the vault + remembered-unlock files (locked-out
  // escape hatch; stored secrets are lost, a fresh keychain can then be
  // created).
  static void eraseVault(const QString &file);
  // Prompt callback: (create?, title, outPassword) -> accepted. Registered
  // by the UI layer (main.cpp); without it the vault stays locked and
  // storage falls back to the legacy per-secret files.
  static void setVaultPrompt(
      std::function<bool(bool create, const QString &title, QString *out)> prompt);

  // ChaCha20 stream primitive (exposed for tests): XOR with keystream.
  static QByteArray chacha20Xor(const QByteArray &key, const QByteArray &nonce, quint32 counter,
                                 const QByteArray &data);
};

// Applies the saved proxy mode to Qt Network. Every request (chat streaming,
// model lists, MCP over HTTP) uses the application proxy, so one call at
// startup and one after the dialog is enough.
void applyProxy(const AppSettings &settings);

} // namespace lazycoder
