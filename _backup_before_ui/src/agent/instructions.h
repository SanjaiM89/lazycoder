// Workspace instruction chain discovery (DSH agent-instructions +
// Kilo rules, bounded form): always-on project conventions loaded from
// AGENTS.md / CLAUDE.md (+ .local.md overlays) along the chain from the
// project root (found via a .git marker) down to the workspace, plus
// user-global files and .lazycoder/rules/*.md style rule directories.
// Distinct from skills, which are on-demand procedures.
#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder {

struct InstructionFile {
  QString path;    // absolute, cleaned
  QString content; // trimmed file body (escaped at render time)
  QString digest;  // sha1 hex of trimmed content
};

struct InstructionChain {
  QVector<InstructionFile> files; // broadest first, most specific last
  QStringList omitted;            // paths dropped/truncated by the budget
  bool truncated = false;         // most-specific file was cut to fit
};

// Climb from startDir to the first ancestor containing a .git entry;
// falls back to startDir itself when there is none.
QString findProjectRoot(const QString &startDir);

// Per-directory instruction candidates, broadest first.
inline const QStringList &instructionCandidates()
{
  static const QStringList candidates{QStringLiteral("AGENTS.md"), QStringLiteral("CLAUDE.md"),
                                      QStringLiteral("AGENTS.local.md"),
                                      QStringLiteral("CLAUDE.local.md")};
  return candidates;
}

// Rule directories at the workspace root (Kilo spellings included),
// *.md files sorted by name.
QStringList ruleDirectoryNames();

// Discover the full chain for a workspace: user-global files, then every
// candidate in each directory from project root down to the workspace,
// then rule-dir files at the workspace root. Identical trimmed contents
// within one directory are deduplicated. The byte budget drops broader
// files first, truncating only the most specific file if it alone is over.
InstructionChain discoverInstructions(const QString &workspaceRoot, int maxBytes = 65536);

// Instruction files in the directories strictly below `ancestorDir`
// (exclusive) down to `dir` (inclusive) - the nested-on-descent set.
QVector<InstructionFile> nestedInstructions(const QString &ancestorDir, const QString &dir);

// SHA-1 hex digest of trimmed content (change detection).
QString instructionDigest(const QString &trimmedContent);

// Escape literal system-reminder breakouts in repo-provided text.
QString escapeInstructionContent(const QString &content);

// Render the chain as one <system-reminder> block for the system prompt.
// Empty when the chain is empty.
QString renderInstructions(const InstructionChain &chain);

// One-line removal notice for a previously injected instruction file.
QString renderInstructionRemoval(const QString &path);

// Cheap change fingerprint (paths + mtimes + sizes of every candidate
// file) so callers can cache discovery across rounds without re-reading
// file contents. Changes whenever the discovered set or any file's
// mtime/size changes.
QString instructionFingerprint(const QString &workspaceRoot);

} // namespace lazycoder
