#include "diff/Syntax.h"

#include <QHash>
#include <QLatin1String>
#include <algorithm>

namespace Syntax {
namespace {

// Longer lines are minified or generated: scanning them on every repaint would cost more than it helps.
constexpr qsizetype kMaxLine = 4000;
constexpr int kInTag = 64; // state: inside <tag …>, other states are 1 + the index of an open block

enum Flag : uint {
    IgnoreCase = 1 << 0,    // keywords
    Preprocessor = 1 << 1,  // #directive at the start of a line
    At = 1 << 2,            // @annotation
    Dollar = 1 << 3,        // $variable
    Hyphen = 1 << 4,        // words may contain "-"
    SpaceBeforeHash = 1 << 5, // # starts a comment only at the start of a word
    NoQuoteInWord = 1 << 6, // a quote after a letter is an apostrophe
    Lifetimes = 1 << 7,     // 'a is not the start of a string
    NoBackslash = 1 << 8,   // \ does not escape a quote
    DigitQuotes = 1 << 9,   // 1'000'000
    ColonKeys = 1 << 10,    // key: value
    EqualsKeys = 1 << 11,   // key = value, [section]
    StringKeys = 1 << 12,   // "key": value
    Markup = 1 << 13,       // <tag attribute="value">
};

struct Block // may span lines
{
    const char *open;
    const char *close;
    Kind kind;
    bool escapes;
};

struct Definition
{
    const char *files; // suffixes, and whole names starting with "="
    const char *keywords;
    const char *lineComments;
    const char *quotes;
    QVector<Block> blocks; // tried in order
    uint flags;
};

const Block kSlashStar{"/*", "*/", Kind::Comment, false};

const QVector<Definition> &definitions()
{
    static const QVector<Definition> all{
        {"c h cc cpp cxx c++ hh hpp hxx inl ino m mm",
         "alignas alignof asm auto bool break case catch char char16_t char32_t char8_t class co_await co_return co_yield concept const "
         "const_cast consteval constexpr constinit continue decltype default delete do double dynamic_cast else emit enum explicit "
         "export extern false final float for friend goto if inline int long mutable namespace new noexcept nullptr operator override "
         "private protected public register reinterpret_cast requires return short signals signed sizeof slots static static_assert "
         "static_cast struct switch template this thread_local throw true try typedef typeid typename union unsigned using virtual "
         "void volatile wchar_t while NULL nil self super",
         "//", "\"'", {kSlashStar, {"R\"(", ")\"", Kind::String, false}}, Preprocessor | At | DigitQuotes},
        {"cs",
         "abstract as async await base bool break byte case catch char checked class const continue decimal default delegate do double "
         "else enum event explicit extern false finally fixed float for foreach get goto if implicit in init int interface internal is "
         "lock long namespace new null object operator out override params partial private protected public readonly record ref "
         "required return sbyte sealed set short sizeof stackalloc static string struct switch this throw true try typeof uint ulong "
         "unchecked unsafe ushort using var virtual void volatile when where while with yield",
         "//", "\"'", {kSlashStar, {"\"\"\"", "\"\"\"", Kind::String, false}, {"@\"", "\"", Kind::String, false}}, Preprocessor},
        {"java",
         "abstract assert boolean break byte case catch char class const continue default do double else enum extends false final "
         "finally float for goto if implements import instanceof int interface long native new non-sealed null package permits private "
         "protected public record return sealed short static strictfp super switch synchronized this throw throws transient true try "
         "var void volatile while yield",
         "//", "\"'", {kSlashStar, {"\"\"\"", "\"\"\"", Kind::String, true}}, At},
        {"kt kts scala sc groovy gradle",
         "abstract actual annotation as assert break by case catch class companion const constructor continue crossinline data def "
         "default do else enum expect extends external false final finally for forSome fun get given if implements implicit import in "
         "infix init inline inner instanceof interface internal is it lateinit lazy match new noinline null object open operator out "
         "override package private protected public reified return sealed set static super suspend switch tailrec this throw throws "
         "trait true try type typealias val var vararg void when where while with yield",
         "//", "\"'", {kSlashStar, {"\"\"\"", "\"\"\"", Kind::String, false}}, At},
        {"js jsx mjs cjs ts tsx mts cts vue svelte qml",
         "abstract any as asserts async await boolean break case catch class const continue debugger declare default delete do else "
         "enum export extends false finally for from function get if implements import in infer instanceof interface is keyof let "
         "namespace never new null number object of override package private property protected public readonly required return "
         "satisfies set signal static string super switch symbol this throw true try type typeof undefined unknown var void while "
         "with yield",
         "//", "\"'", {kSlashStar, {"<!--", "-->", Kind::Comment, false}, {"`", "`", Kind::String, true}}, At},
        {"go",
         "any bool break byte case chan complex128 complex64 const continue default defer else error fallthrough false float32 float64 "
         "for func go goto if import int int16 int32 int64 int8 interface iota map nil package range return rune select string struct "
         "switch true type uint uint16 uint32 uint64 uint8 uintptr var",
         "//", "\"'", {kSlashStar, {"`", "`", Kind::String, false}}, 0},
        {"rs",
         "Self as async await bool break char const continue crate dyn else enum extern f32 f64 false fn for i128 i16 i32 i64 i8 if impl "
         "in isize let loop macro_rules match mod move mut pub ref return self static str struct super trait true type u128 u16 u32 "
         "u64 u8 union unsafe use usize where while",
         "//", "\"'", {kSlashStar, {"r#\"", "\"#", Kind::String, false}}, Lifetimes},
        {"swift",
         "Any Self actor as associatedtype async await break case catch class continue convenience default defer deinit do else enum "
         "extension fallthrough false fileprivate final for func get guard if import in indirect init inout internal is isolated lazy "
         "let mutating nil nonisolated open operator override private protocol public repeat required rethrows return self set some "
         "static struct subscript super switch throw throws true try typealias unowned var weak where while",
         "//", "\"", {kSlashStar, {"\"\"\"", "\"\"\"", Kind::String, true}}, At | Preprocessor},
        {"dart",
         "abstract as assert async await base bool break case catch class const continue covariant default deferred do double dynamic "
         "else enum export extends extension external factory false final finally for get hide if implements import in int interface "
         "is late library mixin new null num of on operator part required rethrow return sealed set show static super switch sync this "
         "throw true try typedef var void when while with yield String",
         "//", "\"'", {kSlashStar, {"'''", "'''", Kind::String, true}, {"\"\"\"", "\"\"\"", Kind::String, true}}, At},
        {"php phtml",
         "abstract and array as bool break callable case catch class clone const continue declare default do echo else elseif empty enum "
         "extends false final finally float fn for foreach function global goto if implements include include_once instanceof insteadof "
         "int interface isset list match mixed namespace new null or parent print private protected public readonly require "
         "require_once return self static string switch throw trait true try unset use var void while xor yield",
         "// #", "\"'", {kSlashStar}, IgnoreCase | Dollar},
        {"py pyw pyi =SConstruct =SConscript",
         "False None True and as assert async await break case class continue def del elif else except finally for from global if import "
         "in is lambda match nonlocal not or pass raise return self try while with yield",
         "#", "\"'", {{"\"\"\"", "\"\"\"", Kind::String, true}, {"'''", "'''", Kind::String, true}}, At},
        {"rb rake gemspec podspec =Gemfile =Rakefile =Podfile =Fastfile =Vagrantfile",
         "BEGIN END alias and attr_accessor attr_reader attr_writer begin break case class def defined? do else elsif end ensure extend "
         "false for if in include module next nil not or private protected public raise redo require require_relative rescue retry "
         "return self super then true undef unless until when while yield",
         "#", "\"'`", {}, SpaceBeforeHash},
        {"sh bash zsh ksh fish =.bashrc =.zshrc =.profile =.bash_profile =PKGBUILD",
         "break case continue declare do done elif else esac eval exec exit export false fi for function if in local readonly return set "
         "shift source then trap true unset until while",
         "#", "\"'", {}, SpaceBeforeHash | Dollar | NoQuoteInWord | Hyphen},
        {"ps1 psm1 psd1",
         "begin break catch class continue data do dynamicparam else elseif end enum exit filter finally for foreach from function if in "
         "param process return switch throw trap try until using while",
         "#", "\"'", {{"<#", "#>", Kind::Comment, false}, {"@\"", "\"@", Kind::String, false}, {"@'", "'@", Kind::String, false}},
         IgnoreCase | Dollar | Hyphen | NoBackslash | SpaceBeforeHash},
        {"bat cmd",
         "call cd defined do echo else endlocal errorlevel exist exit for goto if in not off on pause popd pushd set setlocal shift start",
         ":: rem REM @rem @REM", "\"", {}, IgnoreCase | NoBackslash},
        {"sql psql ddl",
         "add all alter and as asc begin between bigint boolean by cascade case char check column commit constraint create cross database "
         "date decimal declare default delete desc distinct drop else end exists false foreign from full function grant group having if "
         "in index inner insert int integer into is join key left like limit not null numeric offset on or order outer primary procedure "
         "references replace return returns revoke right rollback select set table text then timestamp transaction trigger true truncate "
         "union unique update using values varchar view when where with",
         "--", "\"'`", {kSlashStar}, IgnoreCase | NoBackslash},
        {"lua",
         "and break do else elseif end false for function goto if in local nil not or repeat return then true until while",
         "--", "\"'", {{"--[[", "]]", Kind::Comment, false}, {"[[", "]]", Kind::String, false}}, 0},
        {"css scss sass less qss", "auto important inherit initial none unset", "", "\"'", {kSlashStar}, At | Hyphen | Dollar},
        {"html htm xhtml xml svg xaml ui qrc plist csproj vcxproj props targets xsd xsl xslt resx", "", "", "\"'",
         {{"<!--", "-->", Kind::Comment, false}, {"<![CDATA[", "]]>", Kind::String, false}}, Markup},
        {"json jsonc json5 arb webmanifest", "false null true", "//", "\"", {kSlashStar}, StringKeys},
        {"yaml yml =.clang-format =.clang-tidy", "false no null off on true yes", "#", "\"'", {}, ColonKeys | SpaceBeforeHash | NoQuoteInWord},
        {"toml ini cfg conf properties env editorconfig desktop =.gitconfig =.env", "false no off on true yes", "# ;", "\"'",
         {{"\"\"\"", "\"\"\"", Kind::String, true}}, EqualsKeys | SpaceBeforeHash | NoQuoteInWord},
        {"cmake =CMakeLists.txt",
         "add_compile_definitions add_custom_command add_custom_target add_executable add_library add_subdirectory add_test and break "
         "cmake_minimum_required configure_file continue else elseif endforeach endfunction endif endmacro endwhile exists false "
         "fetchcontent_declare fetchcontent_makeavailable file find_library find_package find_path foreach function get_property if "
         "include include_directories install list macro math message not off on option or project private public interface return set "
         "set_property set_target_properties string target_compile_definitions target_compile_features target_compile_options "
         "target_include_directories target_link_libraries target_sources true unset while",
         "#", "\"", {{"#[[", "]]", Kind::Comment, false}}, IgnoreCase | Dollar},
        {"dockerfile =Dockerfile =Containerfile",
         "add arg as cmd copy entrypoint env expose from healthcheck label maintainer onbuild run shell stopsignal user volume workdir",
         "#", "\"'", {}, IgnoreCase | Dollar | Hyphen | SpaceBeforeHash | NoQuoteInWord},
        {"mk mak =Makefile =makefile =GNUmakefile", "define else endef endif export ifdef ifeq ifndef ifneq include override unexport",
         "#", "\"'", {}, Dollar | NoQuoteInWord},
        {"proto",
         "bool bytes double enum extend extensions false fixed32 fixed64 float import int32 int64 map message oneof option optional "
         "package public repeated required reserved returns rpc service sfixed32 sfixed64 sint32 sint64 stream string syntax true "
         "uint32 uint64 weak",
         "//", "\"'", {kSlashStar}, 0},
    };
    return all;
}

struct Language
{
    QVector<QLatin1String> keywords; // sorted
    QVector<QLatin1String> lineComments;
    QLatin1String quotes;
    QVector<Block> blocks;
    uint flags = 0;
};

QVector<QLatin1String> words(const char *list)
{
    QVector<QLatin1String> out;
    for (const char *p = list; *p;) {
        const char *end = p;
        while (*end && *end != ' ')
            ++end;
        out.append(QLatin1String(p, end - p));
        p = *end ? end + 1 : end;
    }
    return out;
}

const QVector<Language> &languages()
{
    static const QVector<Language> all = [] {
        QVector<Language> v;
        for (const Definition &d : definitions()) {
            Language l{words(d.keywords), words(d.lineComments), QLatin1String(d.quotes), d.blocks, d.flags};
            std::sort(l.keywords.begin(), l.keywords.end());
            v.append(l);
        }
        return v;
    }();
    return all;
}

bool isWord(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_');
}

bool isKeyword(const Language &l, QStringView word)
{
    const Qt::CaseSensitivity cs = l.flags & IgnoreCase ? Qt::CaseInsensitive : Qt::CaseSensitive;
    const auto it = std::lower_bound(l.keywords.cbegin(), l.keywords.cend(), word,
                                     [cs](QLatin1String k, QStringView w) { return w.compare(k, cs) > 0; });
    return it != l.keywords.cend() && word.compare(*it, cs) == 0;
}

// Just after `close`, or -1 when it is not in the rest of the line.
qsizetype endOf(QStringView line, qsizetype from, QLatin1String close, bool escapes)
{
    if (!escapes) {
        const qsizetype at = line.indexOf(close, from);
        return at < 0 ? -1 : at + close.size();
    }
    for (qsizetype i = from; i < line.size(); ++i) {
        if (line[i] == QLatin1Char('\\'))
            ++i;
        else if (line.mid(i).startsWith(close))
            return i + close.size();
    }
    return -1;
}

qsizetype skipSpace(QStringView line, qsizetype i)
{
    while (i < line.size() && line[i].isSpace())
        ++i;
    return i;
}

} // namespace

int languageFor(const QString &path)
{
    static const QHash<QString, int> byName = [] {
        QHash<QString, int> h;
        for (int i = 0; i < definitions().size(); ++i)
            for (QLatin1String w : words(definitions()[i].files))
                h.insert(QString(w), i); // whole names keep their "="
        return h;
    }();
    const QString name = path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
    if (const auto it = byName.constFind(QLatin1Char('=') + name); it != byName.constEnd())
        return *it;
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    return dot < 0 ? -1 : byName.value(name.mid(dot + 1).toLower(), -1);
}

int scan(int language, QStringView line, int state, QVector<Span> *spans)
{
    if (language < 0 || language >= languages().size() || line.size() > kMaxLine)
        return state;
    const Language &l = languages()[language];
    const qsizetype n = line.size();
    auto add = [spans](qsizetype from, qsizetype to, Kind kind) {
        if (spans && to > from)
            spans->append({int(from), int(to - from), kind});
    };
    qsizetype i = 0;
    if (state > 0 && state <= l.blocks.size()) {
        const Block &b = l.blocks[state - 1];
        const qsizetype end = endOf(line, 0, QLatin1String(b.close), b.escapes);
        add(0, end < 0 ? n : end, b.kind);
        if (end < 0)
            return state;
        i = end;
        state = 0;
    }
    bool inTag = state == kInTag;
    const qsizetype first = skipSpace(line, i);

    if (i == 0 && (l.flags & ColonKeys)) {
        qsizetype k = first;
        while (k + 1 < n && line[k] == QLatin1Char('-') && line[k + 1].isSpace()) // "- name: x"
            k = skipSpace(line, k + 1);
        if (k < n && !QLatin1String("#\"'{[&*!|>").contains(line[k]))
            for (qsizetype c = k; c < n; ++c) {
                if (line[c] == QLatin1Char('#') && line[c - 1 >= k ? c - 1 : k].isSpace())
                    break;
                if (line[c] == QLatin1Char(':') && (c + 1 == n || line[c + 1].isSpace())) {
                    add(k, c, Kind::Meta);
                    i = c + 1;
                    break;
                }
            }
    } else if (i == 0 && (l.flags & EqualsKeys) && first < n) {
        if (line[first] == QLatin1Char('[')) {
            const qsizetype close = line.lastIndexOf(QLatin1Char(']'));
            if (close > first) {
                add(first, close + 1, Kind::Keyword);
                i = close + 1;
            }
        } else if (isWord(line[first])) {
            const qsizetype eq = line.indexOf(QLatin1Char('='));
            if (eq > 0) {
                add(first, eq, Kind::Meta);
                i = eq + 1;
            }
        }
    }

    while (i < n) {
        const QChar c = line[i];
        if (c.isSpace()) {
            ++i;
            continue;
        }
        const QStringView rest = line.mid(i);
        const bool afterWord = i > 0 && isWord(line[i - 1]);

        // Comments and strings that may go on in the next line.
        bool opened = false;
        for (int b = 0; b < l.blocks.size() && !inTag; ++b) {
            const QLatin1String open(l.blocks[b].open);
            if (!rest.startsWith(open) || (afterWord && QChar(open.front()).isLetter()))
                continue;
            const qsizetype end = endOf(line, i + open.size(), QLatin1String(l.blocks[b].close), l.blocks[b].escapes);
            add(i, end < 0 ? n : end, l.blocks[b].kind);
            if (end < 0)
                return b + 1;
            i = end;
            opened = true;
            break;
        }
        if (opened)
            continue;

        for (QLatin1String mark : l.lineComments) {
            if (!rest.startsWith(mark))
                continue;
            const QChar lead = mark.back();
            if (lead.isLetter() && (i != first || (rest.size() > mark.size() && !rest[mark.size()].isSpace()))) // rem …
                continue;
            if ((lead == QLatin1Char('#') || lead == QLatin1Char(';')) && (l.flags & SpaceBeforeHash) && i > 0 && !line[i - 1].isSpace())
                continue;
            add(i, n, Kind::Comment);
            return 0;
        }

        if ((l.flags & Preprocessor) && c == QLatin1Char('#') && i == first) {
            qsizetype e = skipSpace(line, i + 1);
            while (e < n && isWord(line[e]))
                ++e;
            add(i, e, Kind::Meta);
            i = e;
            continue;
        }

        if (l.flags & Markup) {
            if (!inTag) {
                if (c == QLatin1Char('<') && i + 1 < n && (line[i + 1].isLetter() || QLatin1String("/!?").contains(line[i + 1]))) {
                    qsizetype e = i + 2;
                    while (e < n && (isWord(line[e]) || QLatin1String(":-.").contains(line[e])))
                        ++e;
                    add(i, e, Kind::Meta);
                    i = e;
                    inTag = true;
                } else {
                    ++i;
                }
                continue;
            }
            if (c == QLatin1Char('>') || rest.startsWith(QLatin1String("/>")) || rest.startsWith(QLatin1String("?>"))) {
                const qsizetype e = c == QLatin1Char('>') ? i + 1 : i + 2;
                add(i, e, Kind::Meta);
                i = e;
                inTag = false;
                continue;
            }
            if (isWord(c)) {
                qsizetype e = i + 1;
                while (e < n && (isWord(line[e]) || QLatin1String(":-.").contains(line[e])))
                    ++e;
                add(i, e, Kind::Number);
                i = e;
                continue;
            }
        }

        if (l.quotes.contains(c) && !(afterWord && (l.flags & NoQuoteInWord))) {
            if (c == QLatin1Char('\'') && (l.flags & Lifetimes)
                && !(i + 2 < n && (line[i + 1] == QLatin1Char('\\') || line[i + 2] == QLatin1Char('\'')))) {
                ++i;
                continue;
            }
            const qsizetype close = endOf(line, i + 1, c == QLatin1Char('"')    ? QLatin1String("\"")
                                                       : c == QLatin1Char('\'') ? QLatin1String("'")
                                                                                : QLatin1String("`"),
                                          !(l.flags & (NoBackslash | Markup)));
            const qsizetype e = close < 0 ? n : close;
            const qsizetype after = skipSpace(line, e);
            add(i, e, (l.flags & StringKeys) && after < n && line[after] == QLatin1Char(':') ? Kind::Meta : Kind::String);
            i = e;
            continue;
        }

        if (c == QLatin1Char('@') && (l.flags & At) && i + 1 < n && (line[i + 1].isLetter() || line[i + 1] == QLatin1Char('_'))) {
            qsizetype e = i + 1;
            while (e < n && (isWord(line[e]) || ((l.flags & Hyphen) && line[e] == QLatin1Char('-'))))
                ++e;
            add(i, e, Kind::Meta);
            i = e;
            continue;
        }

        if (c == QLatin1Char('$') && (l.flags & Dollar) && i + 1 < n) {
            qsizetype e = i + 1;
            if (line[e] == QLatin1Char('{')) {
                const qsizetype close = line.indexOf(QLatin1Char('}'), e);
                e = close < 0 ? n : close + 1;
            } else {
                while (e < n && isWord(line[e]))
                    ++e;
                if (e == i + 1 && QLatin1String("?@#*!$").contains(line[e]))
                    ++e;
            }
            add(i, e, Kind::Number);
            i = e;
            continue;
        }

        if (c.isDigit() && !afterWord) {
            qsizetype e = i + 1;
            while (e < n) {
                const bool range = line[e] == QLatin1Char('.') && e + 1 < n && line[e + 1] == QLatin1Char('.'); // 0..9
                const bool separator = (l.flags & DigitQuotes) && line[e] == QLatin1Char('\'') && e + 1 < n && line[e + 1].isLetterOrNumber();
                if (range || !(isWord(line[e]) || line[e] == QLatin1Char('.') || separator))
                    break;
                ++e;
            }
            add(i, e, Kind::Number);
            i = e;
            continue;
        }

        if (isWord(c)) {
            qsizetype e = i + 1;
            while (e < n && (isWord(line[e]) || ((l.flags & Hyphen) && line[e] == QLatin1Char('-'))))
                ++e;
            // A member called like a keyword is not one: x.default
            const bool member = i > 0 && line[i - 1] == QLatin1Char('.') && !(i > 1 && line[i - 2] == QLatin1Char('.'));
            if (!member && !(afterWord) && isKeyword(l, line.mid(i, e - i)))
                add(i, e, Kind::Keyword);
            i = e;
            continue;
        }
        ++i;
    }
    return inTag ? kInTag : 0;
}

int initialState(int language, const QVector<QStringView> &lines)
{
    if (language < 0 || language >= languages().size() || lines.isEmpty())
        return 0;
    const QVector<Block> &blocks = languages()[language].blocks;
    int comment = 0;
    for (int b = 0; b < blocks.size() && !comment; ++b)
        if (qstrcmp(blocks[b].open, "/*") == 0)
            comment = b + 1;
    if (!comment)
        return 0;
    const QStringView head = lines.first().trimmed();
    if (head == QLatin1String("*") || head.startsWith(QLatin1String("* ")))
        return comment;
    for (QStringView line : lines) {
        if (line.contains(QLatin1String("/*")))
            return 0;
        const QStringView t = line.trimmed();
        // Only at the end of a line: "*/" also turns up in globs and cron times.
        if (t.endsWith(QLatin1String("*/")))
            return t.contains(QLatin1Char('"')) || t.contains(QLatin1Char('\'')) ? 0 : comment;
    }
    return 0;
}

} // namespace Syntax
