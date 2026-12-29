#include "highlighter.h"

#include "theme.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>

using namespace Qt::StringLiterals;

struct Language {
    QStringList lineComments;
    QString blockStart, blockEnd;
    QString quotes;    ///< Characters that begin and end a string in one line.
    QString longQuote; ///< Of strings over several lines, such as a back quote in JavaScript.
    QSet<QString> words;
    bool ignoresCase = false;
    bool keysBeforeColon = false; ///< In YAML and JSON.
    bool keysBeforeEquals = false;
    QString wordCharacters; ///< Which belong to a word besides letters, digits and _.
};

namespace {

QSet<QString> words(const char *text) {
    const QStringList list = QString::fromLatin1(text).split(u' ', Qt::SkipEmptyParts);
    return {list.cbegin(), list.cend()};
}

const QHash<QString, Language> &languages() {
    static const QHash<QString, Language> all = [] {
        QHash<QString, Language> map;
        const auto cLike = [&](const char *name, const char *keywords,
                               const QString &quotes = u"\"'"_s, const QString &longQuote = {}) {
            map.insert(QString::fromLatin1(name), {{u"//"_s},
                                                   u"/*"_s,
                                                   u"*/"_s,
                                                   quotes,
                                                   longQuote,
                                                   words(keywords),
                                                   false,
                                                   false,
                                                   false,
                                                   {}});
        };
        cLike("c",
              "alignas alignof auto bool break case catch char class co_await co_return co_yield "
              "concept const "
              "consteval constexpr constinit const_cast continue decltype default delete do double "
              "dynamic_cast else enum explicit export extern false final float for friend goto if "
              "inline int "
              "long mutable namespace new noexcept nullptr NULL operator override private "
              "protected public "
              "register reinterpret_cast requires return short signed sizeof static static_assert "
              "static_cast struct switch template this thread_local throw true try typedef typeid "
              "typename "
              "union unsigned using virtual void volatile while #include #define #if #ifdef "
              "#ifndef #else "
              "#elif #endif #pragma #undef #error int8_t int16_t int32_t int64_t uint8_t uint16_t "
              "uint32_t "
              "uint64_t size_t");
        cLike("rust",
              "as async await break const continue crate dyn else enum extern false fn for if impl "
              "in let "
              "loop match mod move mut pub ref return self Self static struct super trait true "
              "type union "
              "unsafe use where while bool char f32 f64 i8 i16 i32 i64 i128 isize str u8 u16 u32 "
              "u64 u128 "
              "usize String Vec Option Some None Result Ok Err Box",
              u"\""_s);
        cLike(
            "javascript",
            "abstract any as async await boolean break case catch class const constructor continue "
            "debugger declare default delete do else enum export extends false finally for from "
            "function get if implements import in instanceof interface is keyof let namespace "
            "never "
            "new null number of package private protected public readonly return set static string "
            "super switch this throw true try type typeof undefined unknown var void while yield",
            u"\"'"_s, u"`"_s);
        cLike("java",
              "abstract assert boolean break byte case catch char class const continue data "
              "default do "
              "double else enum extends false final finally float for fun if implements import in "
              "instanceof int interface internal is long native new null object open override "
              "package "
              "private protected public record return sealed short static string super switch "
              "synchronized this throw throws transient true try using val var virtual void "
              "volatile when "
              "while namespace foreach readonly async await");
        cLike("go",
              "break bool byte case chan const continue default defer else error fallthrough false "
              "float32 "
              "float64 for func go goto if import int int8 int16 int32 int64 interface iota map "
              "nil package "
              "range return rune select string struct switch true type uint uint8 uint16 uint32 "
              "uint64 var "
              "any make len cap append",
              u"\"'"_s, u"`"_s);
        cLike(
            "swift",
            "actor any as associatedtype async await break case catch class continue convenience "
            "default "
            "defer deinit do else enum extension fallthrough false fileprivate final for func get "
            "guard if import in init inout internal is lazy let mutating nil nonisolated open "
            "operator "
            "override private protocol public repeat return self Self set some static struct "
            "subscript "
            "super switch throw throws true try typealias var weak where while");
        cLike(
            "php",
            "abstract array as break case catch class const continue declare default do echo else "
            "elseif "
            "empty endforeach endif extends false final finally fn for foreach function global if "
            "implements include instanceof interface isset match namespace new null private "
            "protected "
            "public readonly require require_once return static string switch throw trait true try "
            "use "
            "var void while yield");
        cLike("css", "@media @import @keyframes @font-face @supports @layer @container @property "
                     "important from to "
                     "auto none inherit initial unset flex grid block inline absolute relative "
                     "fixed sticky");
        map[u"css"_s].wordCharacters = u"-@"_s;
        cLike("sql",
              "add all alter and as asc between by case check column constraint create cross "
              "default delete "
              "desc distinct drop else end exists false foreign from full group having if in index "
              "inner "
              "insert integer into is join key left like limit not null on or order outer primary "
              "references right select set table text then true union unique update using values "
              "varchar "
              "view when where with begin commit rollback");
        map[u"sql"_s].ignoresCase = true;
        map[u"sql"_s].lineComments = {u"--"_s};

        const auto hashed = [&](const char *name, const char *keywords,
                                const QString &longQuote = {}) {
            map.insert(
                QString::fromLatin1(name),
                {{u"#"_s}, {}, {}, u"\"'"_s, longQuote, words(keywords), false, false, false, {}});
        };
        hashed("python",
               "and as assert async await break case class continue def del elif else except False "
               "finally "
               "for from global if import in is lambda match None nonlocal not or pass raise "
               "return self "
               "True try while with yield int str float bool list dict set tuple",
               u"\"\"\""_s);
        hashed("shell",
               "if then else elif fi for while until do done case esac in function return local "
               "export "
               "readonly declare unset shift exit set source alias echo cd test true false break "
               "continue trap eval exec begin end and or not switch");
        hashed(
            "ruby",
            "alias and begin break case class def defined do else elsif end ensure false for if in "
            "module next nil not or redo rescue retry return self super then true undef unless "
            "until "
            "when while yield require attr_accessor attr_reader puts");
        hashed("make",
               "ifeq ifneq ifdef ifndef else endif include define endef export override .PHONY");
        hashed(
            "cmake",
            "if else elseif endif foreach endforeach while endwhile function endfunction macro "
            "endmacro "
            "return set unset option include project find_package add_executable add_library "
            "target_link_libraries target_include_directories install message ON OFF TRUE FALSE");
        hashed(
            "docker",
            "FROM AS RUN CMD LABEL EXPOSE ENV ADD COPY ENTRYPOINT VOLUME USER WORKDIR ARG ONBUILD "
            "HEALTHCHECK SHELL");
        hashed("yaml", "true false null yes no on off");
        map[u"yaml"_s].keysBeforeColon = true;
        hashed("toml", "true false");
        map[u"toml"_s].keysBeforeEquals = true;
        map[u"toml"_s].lineComments = {u"#"_s, u";"_s};
        map.insert(
            u"json"_s,
            {{u"//"_s}, {}, {}, u"\""_s, {}, words("true false null"), false, true, false, {}});
        map.insert(
            u"lua"_s,
            {{u"--"_s},
             u"--[["_s,
             u"]]"_s,
             u"\"'"_s,
             {},
             words("and break do else elseif end false for function goto if in local nil not or "
                   "repeat return then true until while"),
             false,
             false,
             false,
             {}});
        // These have rules of their own.
        map.insert(u"markup"_s, {});
        map.insert(u"markdown"_s, {});
        map.insert(u"diff"_s, {});
        return map;
    }();
    return all;
}

} // namespace

CodeColors codeColors(bool dark) {
    if (dark)
        return {QColor(0xC7, 0x92, 0xEA), QColor(0x9C, 0xD6, 0x9A), QColor(0xF2, 0xA9, 0x6B),
                QColor(0x8A, 0x93, 0x9B), QColor(0x82, 0xB4, 0xFF)};
    return {QColor(0x82, 0x3F, 0xC9), QColor(0x1B, 0x7A, 0x34), QColor(0xB0, 0x54, 0x0A),
            QColor(0x6B, 0x74, 0x7C), QColor(0x1A, 0x5F, 0xC4)};
}

QString Highlighter::languageOf(const QString &fileName, const QString &beginning) {
    static const QHash<QString, QString> byExtension = [] {
        QHash<QString, QString> map;
        const auto add = [&](const QString &language, const char *extensions) {
            for (const QString &extension : QString::fromLatin1(extensions).split(u' '))
                map.insert(extension, language);
        };
        add(u"c"_s, "c h cc cpp cxx hpp hh hxx m mm ino glsl frag vert comp hlsl wgsl");
        add(u"rust"_s, "rs");
        add(u"javascript"_s, "js mjs cjs jsx ts mts cts tsx qml");
        add(u"java"_s, "java kt kts cs scala groovy gradle dart");
        add(u"go"_s, "go");
        add(u"swift"_s, "swift");
        add(u"php"_s, "php");
        add(u"css"_s, "css scss sass less");
        add(u"sql"_s, "sql");
        add(u"python"_s, "py pyw pyi");
        add(u"shell"_s, "sh bash zsh fish ps1 bat cmd profile env pkgbuild");
        add(u"ruby"_s, "rb rake gemspec pl pm r");
        add(u"make"_s, "mk mak");
        add(u"cmake"_s, "cmake");
        add(u"yaml"_s, "yaml yml");
        add(u"toml"_s,
            "toml ini cfg conf desktop service timer properties editorconfig gitconfig lock rules");
        add(u"json"_s, "json jsonc json5 webmanifest geojson ipynb");
        add(u"lua"_s, "lua");
        add(u"markup"_s,
            "xml html htm xhtml svg vue svelte plist ui qrc xsl xsd rss atom kml gpx csproj");
        add(u"markdown"_s, "md markdown mdx");
        add(u"diff"_s, "diff patch");
        return map;
    }();
    const QString name = fileName.toLower();
    if (name == "makefile"_L1 || name == "gnumakefile"_L1)
        return u"make"_s;
    if (name == "cmakelists.txt"_L1)
        return u"cmake"_s;
    if (name.startsWith("dockerfile"_L1) || name == "containerfile"_L1)
        return u"docker"_s;
    if (name == "pkgbuild"_L1 || name.startsWith(".bash"_L1) || name.startsWith(".zsh"_L1))
        return u"shell"_s;
    const qsizetype dot = name.lastIndexOf(u'.');
    if (const QString found = dot < 0 ? QString() : byExtension.value(name.sliced(dot + 1));
        !found.isEmpty())
        return found;
    if (beginning.startsWith("#!"_L1)) {
        const QString line = beginning.section(u'\n', 0, 0);
        if (line.contains("python"_L1))
            return u"python"_s;
        if (line.contains("node"_L1) || line.contains("deno"_L1) || line.contains("bun"_L1))
            return u"javascript"_s;
        if (line.contains("ruby"_L1) || line.contains("perl"_L1))
            return u"ruby"_s;
        if (line.contains("lua"_L1))
            return u"lua"_s;
        return u"shell"_s;
    }
    if (beginning.startsWith("<?xml"_L1) ||
        beginning.startsWith("<!DOCTYPE"_L1, Qt::CaseInsensitive))
        return u"markup"_s;
    return {};
}

Highlighter::Highlighter(QTextDocument *document) : QSyntaxHighlighter(document) {}

void Highlighter::setLanguage(const QString &language) {
    const auto found = languages().constFind(language);
    m_language = found == languages().cend() ? nullptr : &*found;
    m_name = language;
    rehighlight();
}

void Highlighter::highlightBlock(const QString &text) {
    if (!m_language)
        return;
    if (m_name == "markup"_L1)
        return highlightMarkup(text);
    if (m_name == "markdown"_L1)
        return highlightMarkdown(text);
    if (m_name == "diff"_L1)
        return highlightDiff(text);

    enum State { Usual = 0, InComment = 1, InLongString = 2 };
    const Language &language = *m_language;
    const CodeColors colors = codeColors(Theme::the().colors().dark);
    const QStringView view(text);
    int state = qMax(0, previousBlockState());
    qsizetype at = 0;
    const auto paint = [&](qsizetype from, qsizetype to, const QColor &color) {
        setFormat(static_cast<int>(from), static_cast<int>(to - from), color);
    };
    /// Goes on with something that may have begun in an earlier line, up to its end mark.
    const auto finish = [&](qsizetype from, qsizetype searchFrom, const QString &end,
                            const QColor &color, State inside) {
        const qsizetype found = view.indexOf(end, searchFrom);
        at = found < 0 ? text.size() : found + end.size();
        state = found < 0 ? inside : Usual;
        paint(from, at, color);
    };
    if (state == InComment)
        finish(0, 0, language.blockEnd, colors.comment, InComment);
    else if (state == InLongString)
        finish(0, 0, language.longQuote, colors.string, InLongString);

    while (at < text.size()) {
        const QChar letter = text.at(at);
        const auto startsHere = [&](const QString &mark) {
            return !mark.isEmpty() && view.sliced(at).startsWith(mark);
        };
        if (startsHere(language.blockStart)) {
            finish(at, at + language.blockStart.size(), language.blockEnd, colors.comment,
                   InComment);
            continue;
        }
        if (startsHere(language.longQuote)) {
            finish(at, at + language.longQuote.size(), language.longQuote, colors.string,
                   InLongString);
            continue;
        }
        const bool comment =
            std::any_of(language.lineComments.cbegin(), language.lineComments.cend(), startsHere);
        // In a shell $# and ${a#b} are no comments, and neither is # inside of a word.
        const bool inWord = letter == u'#' && at > 0 && !text.at(at - 1).isSpace();
        if (comment && !inWord) {
            paint(at, text.size(), colors.comment);
            break;
        }
        if (language.quotes.contains(letter)) {
            qsizetype end = at + 1;
            while (end < text.size() && text.at(end) != letter)
                end += text.at(end) == u'\\' ? 2 : 1;
            end = qMin(end + 1, text.size());
            const bool key =
                language.keysBeforeColon && view.sliced(end).trimmed().startsWith(u':');
            paint(at, end, key ? colors.name : colors.string);
            at = end;
            continue;
        }
        const auto belongs = [&](QChar one) {
            return one.isLetterOrNumber() || one == u'_' || language.wordCharacters.contains(one);
        };
        if (letter.isDigit()) {
            qsizetype end = at;
            while (end < text.size() && (belongs(text.at(end)) || text.at(end) == u'.'))
                ++end;
            paint(at, end, colors.number);
            at = end;
            continue;
        }
        if (belongs(letter) || letter == u'#' || letter == u'@' || letter == u'.') {
            qsizetype end = at + 1;
            while (end < text.size() && belongs(text.at(end)))
                ++end;
            const QString word = text.sliced(at, end - at);
            const QStringView rest = view.sliced(end).trimmed();
            const bool firstWord = view.first(at).trimmed().isEmpty();
            if (language.words.contains(language.ignoresCase ? word.toLower() : word))
                paint(at, end, colors.keyword);
            else if (rest.startsWith(u'(') && end - at > 1)
                paint(at, end, colors.name);
            else if ((language.keysBeforeColon && rest.startsWith(u':')) ||
                     (language.keysBeforeEquals && firstWord && rest.startsWith(u'=')))
                paint(at, end, colors.name);
            at = end;
            continue;
        }
        if (language.keysBeforeEquals && letter == u'[' && view.first(at).trimmed().isEmpty()) {
            paint(at, text.size(), colors.keyword);
            break;
        }
        ++at;
    }
    setCurrentBlockState(state);
}

void Highlighter::highlightMarkup(const QString &text) {
    enum State { Usual = 0, InComment = 1, InTag = 2 };
    const CodeColors colors = codeColors(Theme::the().colors().dark);
    int state = qMax(0, previousBlockState());
    qsizetype at = 0;
    while (at < text.size()) {
        if (state == InComment) {
            const qsizetype end = text.indexOf("-->"_L1, at);
            const qsizetype to = end < 0 ? text.size() : end + 3;
            setFormat(static_cast<int>(at), static_cast<int>(to - at), colors.comment);
            at = to;
            state = end < 0 ? InComment : Usual;
        } else if (state == InTag) {
            const QChar letter = text.at(at);
            qsizetype end = at + 1;
            if (letter == u'>') {
                state = Usual;
            } else if (letter == u'"' || letter == u'\'') {
                end = text.indexOf(letter, at + 1);
                end = end < 0 ? text.size() : end + 1;
                setFormat(static_cast<int>(at), static_cast<int>(end - at), colors.string);
            } else if (letter.isLetter()) {
                while (end < text.size() &&
                       (text.at(end).isLetterOrNumber() || u"-_:.@"_s.contains(text.at(end))))
                    ++end;
                const bool tag = at > 0 && (text.at(at - 1) == u'<' || text.at(at - 1) == u'/' ||
                                            text.at(at - 1) == u'?');
                setFormat(static_cast<int>(at), static_cast<int>(end - at),
                          tag ? colors.keyword : colors.name);
            }
            at = end;
        } else {
            const qsizetype next = text.indexOf(u'<', at);
            if (next < 0)
                break;
            state = QStringView(text).sliced(next).startsWith("<!--"_L1) ? InComment : InTag;
            at = state == InTag ? next + 1 : next;
        }
    }
    setCurrentBlockState(state);
}

void Highlighter::highlightMarkdown(const QString &text) {
    const CodeColors colors = codeColors(Theme::the().colors().dark);
    const auto length = static_cast<int>(text.size());
    const bool fence = text.trimmed().startsWith("```"_L1);
    const bool inside = previousBlockState() == 1;
    setCurrentBlockState(fence ? !inside : inside);
    if (fence || inside) {
        setFormat(0, length, colors.string);
        return;
    }
    if (text.startsWith(u'#')) {
        QTextCharFormat heading;
        heading.setForeground(colors.keyword);
        heading.setFontWeight(QFont::DemiBold);
        setFormat(0, length, heading);
        return;
    }
    if (text.trimmed().startsWith(u'>'))
        setFormat(0, length, colors.comment);
    static const QRegularExpression code(u"`[^`]+`"_s);
    static const QRegularExpression link(u"\\[[^\\]]*\\]\\([^)]*\\)"_s);
    static const QRegularExpression bullet(u"^\\s*([-*+]|\\d+\\.)\\s"_s);
    const auto paint = [&](const QRegularExpression &what, const QColor &color) {
        for (const QRegularExpressionMatch &match : what.globalMatch(text))
            setFormat(static_cast<int>(match.capturedStart()),
                      static_cast<int>(match.capturedLength()), color);
    };
    paint(link, colors.name);
    paint(code, colors.string);
    paint(bullet, colors.number);
}

void Highlighter::highlightDiff(const QString &text) {
    const CodeColors colors = codeColors(Theme::the().colors().dark);
    const auto length = static_cast<int>(text.size());
    if (text.startsWith("@@"_L1))
        setFormat(0, length, colors.keyword);
    else if (text.startsWith("diff "_L1) || text.startsWith("+++"_L1) || text.startsWith("---"_L1))
        setFormat(0, length, colors.name);
    else if (text.startsWith(u'+'))
        setFormat(0, length, colors.string);
    else if (text.startsWith(u'-'))
        setFormat(0, length, Theme::the().colors().danger);
}
