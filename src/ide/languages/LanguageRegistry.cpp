#include "ide/languages/LanguageRegistry.h"

#include <QFileInfo>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>

namespace {
QStringList words(const char *value) {
    if (!value) return {};
    return QString::fromLatin1(value).split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

LanguageDefinition makeLanguage(const QString &id, const QString &name,
                                const QStringList &extensions, const char *keywords,
                                const QString &lineComment, int indentWidth = 4) {
    LanguageDefinition d;
    d.id = id;
    d.name = name;
    d.extensions = extensions;
    d.keywords = words(keywords);
    d.lineComment = lineComment;
    d.indentWidth = indentWidth;
    d.brackets = {{QLatin1Char('('), QLatin1Char(')')},
                  {QLatin1Char('['), QLatin1Char(']')},
                  {QLatin1Char('{'), QLatin1Char('}')}};
    return d;
}
}

LanguageRegistry &LanguageRegistry::instance() {
    static LanguageRegistry registry;
    return registry;
}

LanguageRegistry::LanguageRegistry() {
    auto add = [this](LanguageDefinition d) { registerLanguage(std::move(d)); };

    auto cpp = makeLanguage(QStringLiteral("cpp"), QStringLiteral("C++"),
        {QStringLiteral("c"), QStringLiteral("cc"), QStringLiteral("cpp"),
         QStringLiteral("cxx"), QStringLiteral("h"), QStringLiteral("hh"),
         QStringLiteral("hpp"), QStringLiteral("hxx"), QStringLiteral("ixx")},
        "alignas alignof and asm auto bool break case catch char class const constexpr \
         continue decltype default delete do double else enum explicit export extern \
         false float for friend goto if inline int long mutable namespace new noexcept \
         nullptr operator private protected public register reinterpret_cast return \
         short signed sizeof static static_assert static_cast struct switch template this \
         throw true try typedef typeid typename union unsigned using virtual void volatile \
         wchar_t while", QStringLiteral("//"));
    cpp.blockCommentStart = QStringLiteral("/*"); cpp.blockCommentEnd = QStringLiteral("*/");
    cpp.lspLanguageId = QStringLiteral("cpp");
    cpp.languageServer = {QStringLiteral("clangd"), {QStringLiteral("--background-index")}};
    cpp.formatter = {QStringLiteral("clang-format"), {QStringLiteral("--assume-filename={file}")}};
    add(cpp);

    auto c = makeLanguage(QStringLiteral("c"), QStringLiteral("C"),
        {QStringLiteral("h"), QStringLiteral("c")},
        "auto break case char const continue default do double else enum extern float for \
         goto if inline int long register restrict return short signed sizeof static struct \
         switch typedef union unsigned void volatile while", QStringLiteral("//"));
    c.blockCommentStart = QStringLiteral("/*"); c.blockCommentEnd = QStringLiteral("*/");
    c.lspLanguageId = QStringLiteral("c"); c.languageServer = cpp.languageServer;
    c.formatter = cpp.formatter;
    // Keep C's h-file preference explicit: C++ is the default for ambiguous .h.
    c.extensions.removeAll(QStringLiteral("h"));
    add(c);

    auto py = makeLanguage(QStringLiteral("python"), QStringLiteral("Python"),
        {QStringLiteral("py"), QStringLiteral("pyw"), QStringLiteral("pyi")},
        "and as assert async await break class continue def del elif else except False \
         finally for from global if import in is lambda None nonlocal not or pass raise \
         return True try while with yield", QStringLiteral("#"), 4);
    py.indentAfter = {QStringLiteral(":")};
    py.shebangPatterns = {QStringLiteral("python"), QStringLiteral("pypy")};
    py.lspLanguageId = QStringLiteral("python");
    py.languageServer = {QStringLiteral("pylsp"), {}};
    py.formatter = {QStringLiteral("black"), {QStringLiteral("--quiet"), QStringLiteral("-")}};
    py.run = {QStringLiteral("python"), {QStringLiteral("{file}")}};
    add(py);

    auto js = makeLanguage(QStringLiteral("javascript"), QStringLiteral("JavaScript"),
        {QStringLiteral("js"), QStringLiteral("jsx"), QStringLiteral("mjs"), QStringLiteral("cjs")},
        "async await break case catch class const continue debugger default delete do else \
         export extends false finally for from function if import in instanceof let new null \
         return super switch this throw true try typeof undefined var void while with yield",
        QStringLiteral("//"));
    js.blockCommentStart = QStringLiteral("/*"); js.blockCommentEnd = QStringLiteral("*/");
    js.lspLanguageId = QStringLiteral("javascript");
    js.languageServer = {QStringLiteral("typescript-language-server"), {QStringLiteral("--stdio")}};
    js.formatter = {QStringLiteral("prettier"), {QStringLiteral("--stdin-filepath={file}")}};
    js.run = {QStringLiteral("node"), {QStringLiteral("{file}")}};
    add(js);

    auto ts = makeLanguage(QStringLiteral("typescript"), QStringLiteral("TypeScript"),
        {QStringLiteral("ts"), QStringLiteral("tsx"), QStringLiteral("mts"), QStringLiteral("cts")},
        "abstract any as asserts async await boolean break case catch class const \
         constructor continue declare default delete do else enum export extends false \
         finally for from function if implements import in infer instanceof interface is \
         keyof let namespace never new null number object private protected public readonly \
         return static string super switch symbol this throw true try type typeof undefined \
         unique unknown var void while", QStringLiteral("//"));
    ts.blockCommentStart = QStringLiteral("/*"); ts.blockCommentEnd = QStringLiteral("*/");
    ts.lspLanguageId = QStringLiteral("typescript");
    ts.languageServer = {QStringLiteral("typescript-language-server"), {QStringLiteral("--stdio")}};
    ts.formatter = js.formatter;
    add(ts);

    auto rs = makeLanguage(QStringLiteral("rust"), QStringLiteral("Rust"),
        {QStringLiteral("rs")}, "as async await break const continue crate dyn else enum extern \
         false fn for if impl in let loop match mod move mut pub ref return self Self static \
         struct super trait true type unsafe use where while", QStringLiteral("//"));
    rs.blockCommentStart = QStringLiteral("/*"); rs.blockCommentEnd = QStringLiteral("*/");
    rs.languageServer = {QStringLiteral("rust-analyzer"), {}};
    rs.formatter = {QStringLiteral("rustfmt"), {QStringLiteral("--emit"), QStringLiteral("stdout")}};
    rs.run = {QStringLiteral("cargo"), {QStringLiteral("run")}};
    add(rs);

    auto go = makeLanguage(QStringLiteral("go"), QStringLiteral("Go"), {QStringLiteral("go")},
        "break case chan const continue default defer else fallthrough for func go goto if \
         import interface map package range return select struct switch type var", QStringLiteral("//"));
    go.blockCommentStart = QStringLiteral("/*"); go.blockCommentEnd = QStringLiteral("*/");
    go.lspLanguageId = QStringLiteral("go"); go.languageServer = {QStringLiteral("gopls"), {}};
    go.formatter = {QStringLiteral("gofmt"), {}};
    go.build = {QStringLiteral("go"), {QStringLiteral("build"), QStringLiteral("./...")}};
    add(go);

    auto java = makeLanguage(QStringLiteral("java"), QStringLiteral("Java"),
        {QStringLiteral("java")}, "abstract assert boolean break byte case catch char class \
         const continue default do double else enum extends final finally float for goto if \
         implements import instanceof int interface long native new package private protected \
         public return short static strictfp super switch synchronized this throw throws \
         transient try void volatile while", QStringLiteral("//"));
    java.blockCommentStart = QStringLiteral("/*"); java.blockCommentEnd = QStringLiteral("*/");
    java.lspLanguageId = QStringLiteral("java"); java.languageServer = {QStringLiteral("jdtls"), {}};
    add(java);

    auto shell = makeLanguage(QStringLiteral("shell"), QStringLiteral("Shell Script"),
        {QStringLiteral("sh"), QStringLiteral("bash"), QStringLiteral("zsh")},
        "case do done elif else esac fi for function if in select then time until while", QStringLiteral("#"));
    shell.indentAfter = {QStringLiteral("then"), QStringLiteral("do")};
    shell.shebangPatterns = {QStringLiteral("/sh"), QStringLiteral("bash"), QStringLiteral("zsh")};
    shell.indentWidth = 2; shell.run = {QStringLiteral("bash"), {QStringLiteral("{file}")}};
    add(shell);

    auto sql = makeLanguage(QStringLiteral("sql"), QStringLiteral("SQL"),
        {QStringLiteral("sql")}, "alter and as asc between by case cast check column constraint \
         create cross current_date database delete desc distinct drop else end exists from \
         full group having in index inner insert into is join left like limit not null offset \
         on or order outer primary references right select set table then union unique update \
         values view when where", QStringLiteral("--"));
    sql.blockCommentStart = QStringLiteral("/*"); sql.blockCommentEnd = QStringLiteral("*/");
    add(sql);

    auto html = makeLanguage(QStringLiteral("html"), QStringLiteral("HTML"),
        {QStringLiteral("html"), QStringLiteral("htm"), QStringLiteral("xhtml")},
        "doctype", QString());
    html.fileNames = {QStringLiteral("index.html")};
    html.brackets = {{QLatin1Char('<'), QLatin1Char('>')}};
    html.blockCommentStart = QStringLiteral("<!--"); html.blockCommentEnd = QStringLiteral("-->");
    add(html);

    auto css = makeLanguage(QStringLiteral("css"), QStringLiteral("CSS"),
        {QStringLiteral("css"), QStringLiteral("scss"), QStringLiteral("sass"), QStringLiteral("less")},
        "important", QString());
    css.blockCommentStart = QStringLiteral("/*"); css.blockCommentEnd = QStringLiteral("*/");
    add(css);

    auto json = makeLanguage(QStringLiteral("json"), QStringLiteral("JSON"),
        {QStringLiteral("json"), QStringLiteral("jsonc"), QStringLiteral("json5")},
        "false null true", QString());
    json.formatter = {QStringLiteral("jq"), {QStringLiteral(".")}};
    add(json);

    auto yaml = makeLanguage(QStringLiteral("yaml"), QStringLiteral("YAML"),
        {QStringLiteral("yaml"), QStringLiteral("yml")}, "false null true", QStringLiteral("#"));
    add(yaml);

    auto markdown = makeLanguage(QStringLiteral("markdown"), QStringLiteral("Markdown"),
        {QStringLiteral("md"), QStringLiteral("markdown"), QStringLiteral("mdx")}, "", QString());
    add(markdown);

    auto cmake = makeLanguage(QStringLiteral("cmake"), QStringLiteral("CMake"),
        {QStringLiteral("cmake")}, "and break build_command build_name case cmake_host_system_information \
         cmake_minimum_required continue else elseif enable_language endforeach endfunction endif \
         endmacro endwhile execute_process file find_package foreach function if include list \
         macro message option project return set string target_link_libraries while", QStringLiteral("#"));
    cmake.fileNames = {QStringLiteral("CMakeLists.txt")};
    cmake.formatter = {QStringLiteral("cmake-format"), {}};
    add(cmake);

    auto ruby = makeLanguage(QStringLiteral("ruby"), QStringLiteral("Ruby"),
        {QStringLiteral("rb"), QStringLiteral("rake")},
        "alias and begin break case class def defined do else elsif end ensure false for if \
         in module next nil not or redo rescue retry return self super then true undef unless \
         until when while yield", QStringLiteral("#"));
    ruby.shebangPatterns = {QStringLiteral("ruby")};
    add(ruby);

    auto php = makeLanguage(QStringLiteral("php"), QStringLiteral("PHP"),
        {QStringLiteral("php"), QStringLiteral("phtml")},
        "abstract and array as break callable case catch class clone const continue declare \
         default do else elseif enddeclare endfor endforeach endif endswitch endwhile extends \
         final finally fn for foreach function global goto if implements include include_once \
         instanceof insteadof interface namespace new or private protected public require \
         require_once return static switch throw trait try use var while xor", QStringLiteral("//"));
    php.blockCommentStart = QStringLiteral("/*"); php.blockCommentEnd = QStringLiteral("*/");
    add(php);
}

void LanguageRegistry::registerLanguage(LanguageDefinition definition) {
    definition.id = definition.id.trimmed().toLower();
    if (definition.id.isEmpty() || definition.name.isEmpty()) return;
    const QString id = definition.id;
    for (QString ext : definition.extensions) {
        ext = ext.trimmed().toLower();
        if (!ext.isEmpty()) m_extensions.insert(ext, id);
    }
    for (QString name : definition.fileNames) {
        name = name.trimmed().toLower();
        if (!name.isEmpty()) m_fileNames.insert(name, id);
    }
    m_languages.insert(id, std::move(definition));
}

bool LanguageRegistry::loadManifest(const QString &filePath, QString *error) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Cannot open language manifest: ") + file.errorString();
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (!document.isObject()) {
        if (error) *error = QStringLiteral("Invalid language manifest: ") + parseError.errorString();
        return false;
    }
    const QJsonObject root = document.object();
    LanguageDefinition d;
    d.id = root.value(QStringLiteral("id")).toString();
    d.name = root.value(QStringLiteral("name")).toString();
    auto strings = [](const QJsonValue &value) {
        QStringList result;
        for (const QJsonValue &entry : value.toArray())
            if (entry.isString()) result.append(entry.toString());
        return result;
    };
    d.extensions = strings(root.value(QStringLiteral("extensions")));
    d.fileNames = strings(root.value(QStringLiteral("fileNames")));
    d.mimeTypes = strings(root.value(QStringLiteral("mimeTypes")));
    d.shebangPatterns = strings(root.value(QStringLiteral("shebangPatterns")));
    d.keywords = strings(root.value(QStringLiteral("keywords")));
    d.indentAfter = strings(root.value(QStringLiteral("indentAfter")));
    d.lineComment = root.value(QStringLiteral("lineComment")).toString();
    d.blockCommentStart = root.value(QStringLiteral("blockCommentStart")).toString();
    d.blockCommentEnd = root.value(QStringLiteral("blockCommentEnd")).toString();
    d.indentWidth = qBound(1, root.value(QStringLiteral("indentWidth")).toInt(4), 8);
    d.useTabs = root.value(QStringLiteral("useTabs")).toBool(false);
    const QJsonObject brackets = root.value(QStringLiteral("brackets")).toObject();
    for (auto it = brackets.begin(); it != brackets.end(); ++it)
        if (it.key().size() == 1 && it.value().toString().size() == 1)
            d.brackets.insert(it.key().at(0), it.value().toString().at(0));
    const QJsonObject lsp = root.value(QStringLiteral("lsp")).toObject();
    d.lspLanguageId = lsp.value(QStringLiteral("languageId")).toString();
    auto tool = [&strings](const QJsonValue &value) {
        const QJsonObject object = value.toObject();
        return LanguageDefinition::ExternalTool{object.value(QStringLiteral("program")).toString(),
                                                strings(object.value(QStringLiteral("arguments")))};
    };
    d.languageServer = tool(lsp);
    d.formatter = tool(root.value(QStringLiteral("formatter")));
    d.debugger = tool(root.value(QStringLiteral("debugger")));
    d.build = tool(root.value(QStringLiteral("build")));
    d.run = tool(root.value(QStringLiteral("run")));
    if (d.id.trimmed().isEmpty() || d.name.trimmed().isEmpty()) {
        if (error) *error = QStringLiteral("Language manifest requires non-empty id and name.");
        return false;
    }
    registerLanguage(std::move(d));
    return true;
}

int LanguageRegistry::loadDirectory(const QString &directory, QStringList *errors) {
    int loaded = 0;
    QDirIterator files(directory, {QStringLiteral("language.json")}, QDir::Files,
                       QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const QString path = files.next();
        QString error;
        if (loadManifest(path, &error)) ++loaded;
        else if (errors) errors->append(path + QStringLiteral(": ") + error);
    }
    return loaded;
}

const LanguageDefinition *LanguageRegistry::language(const QString &id) const {
    const auto it = m_languages.constFind(id.trimmed().toLower());
    return it == m_languages.cend() ? nullptr : &it.value();
}

const LanguageDefinition *LanguageRegistry::languageForExtension(const QString &extension) const {
    const QString ext = extension.trimmed().remove(QLatin1Char('.')).toLower();
    const auto it = m_extensions.constFind(ext);
    return it == m_extensions.cend() ? nullptr : language(it.value());
}

const LanguageDefinition *LanguageRegistry::detect(const QString &filePath,
                                                    const QByteArray &initialBytes) const {
    const QFileInfo info(filePath);
    const QString fileName = info.fileName().toLower();
    const auto byName = m_fileNames.constFind(fileName);
    if (byName != m_fileNames.cend()) return language(byName.value());
    if (const auto *byExt = languageForExtension(info.suffix())) return byExt;

    const QString firstLine = QString::fromUtf8(initialBytes.left(512)).section(QLatin1Char('\n'), 0, 0);
    if (!firstLine.startsWith(QStringLiteral("#!"))) return nullptr;
    for (auto it = m_languages.cbegin(); it != m_languages.cend(); ++it) {
        for (const QString &pattern : it->shebangPatterns) {
            if (firstLine.contains(QRegularExpression(QRegularExpression::escape(pattern),
                                                     QRegularExpression::CaseInsensitiveOption)))
                return &it.value();
        }
    }
    return nullptr;
}

QVector<LanguageDefinition> LanguageRegistry::languages() const {
    QVector<LanguageDefinition> result;
    result.reserve(m_languages.size());
    for (const auto &definition : m_languages) result.append(definition);
    std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
        return a.name.localeAwareCompare(b.name) < 0;
    });
    return result;
}

QStringList LanguageRegistry::languageIds() const {
    QStringList result = m_languages.keys();
    result.sort();
    return result;
}
