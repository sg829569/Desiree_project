#include "FileTool.h"
#include "Util.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cwctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace ds {

namespace {

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::wstring LowerWide(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return value;
}

size_t FindIgnoreCase(const std::string& text, const std::string& needle, size_t from = 0) {
    if (needle.empty()) return from;
    std::string hay = Lower(text.substr(from));
    size_t found = hay.find(Lower(needle));
    return found == std::string::npos ? std::string::npos : from + found;
}

std::string FormatBytes(uint64_t bytes) {
    static const char* units[] = { "B", "KiB", "MiB", "GiB", "TiB" };
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit + 1 < 5) { value /= 1024.0; ++unit; }
    std::ostringstream out;
    out.setf(std::ios::fixed);
    out.precision(unit == 0 ? 0 : 1);
    out << value << " " << units[unit];
    return out.str();
}

bool HasWidePrefix(const std::wstring& value, const std::wstring& prefix) {
    if (prefix.empty()) return true;
    if (value.size() < prefix.size()) return false;
    if (value.compare(0, prefix.size(), prefix) != 0) return false;
    return value.size() == prefix.size() || prefix.back() == L'\\' || value[prefix.size()] == L'\\';
}

bool IsSensitiveName(const std::wstring& path) {
    size_t slash = path.find_last_of(L"\\/");
    std::wstring name = LowerWide(slash == std::wstring::npos ? path : path.substr(slash + 1));
    if (name == L"config.json" || name == L"opencode.jsonc" || name == L"service.json" || name == L".env" ||
        name == L".env.local" || name == L"id_rsa" || name == L"id_ed25519") return true;
    static const wchar_t* suffixes[] = { L".key", L".pem", L".pfx", L".p12", L".fnk", L".secret" };
    for (const wchar_t* suffix : suffixes) {
        std::wstring s = suffix;
        if (name.size() >= s.size() && name.compare(name.size() - s.size(), s.size(), s) == 0) return true;
    }
    return false;
}

bool IsProtected(const std::wstring& path, bool destructive) {
    std::wstring value = LowerWide(path);
    std::replace(value.begin(), value.end(), L'/', L'\\');
    if (value == L"c:\\") return destructive;

    static const wchar_t* roots[] = {
        L"c:\\windows", L"c:\\program files", L"c:\\program files (x86)", L"c:\\programdata",
        L"c:\\system volume information", L"c:\\$recycle.bin", L"c:\\users\\all users",
        L"c:\\users\\default", L"c:\\users\\public", L"c:\\users\\sg829\\appdata",
        L"c:\\users\\sg829\\.config", L"c:\\users\\sg829\\.local", L"c:\\users\\sg829\\.secrets",
        L"c:\\users\\sg829\\documents\\desiree_project"
    };
    for (const wchar_t* root : roots) {
        if (HasWidePrefix(value, root)) return true;
    }

    std::wstring exe = LowerWide(ExeDirectory());
    std::replace(exe.begin(), exe.end(), L'/', L'\\');
    if (!exe.empty() && HasWidePrefix(value, exe)) return true;

    if (destructive && IsSensitiveName(path)) return true;
    return false;
}

bool NormalizePath(const std::string& raw, std::wstring& out, std::string& error) {
    std::string value = Trim(raw);
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
        value = value.substr(1, value.size() - 2);
    value = ReplaceAll(value, "/", "\\");
    if (value.size() < 3 || std::toupper(static_cast<unsigned char>(value[0])) != 'C' ||
        value[1] != ':' || value[2] != '\\') {
        error = "path must be an absolute path under C:\\";
        return false;
    }
    fs::path path(Utf8ToWide(value));
    std::error_code ec;
    std::wstring normalized = path.lexically_normal().wstring();
    std::wstring lower = LowerWide(normalized);
    if (lower != L"c:\\" && lower.compare(0, 3, L"c:\\") != 0) {
        error = "path escapes the C drive";
        return false;
    }
    out = normalized;
    return true;
}

std::string ReadAttrValue(const std::string& text, const std::string& key) {
    size_t pos = FindIgnoreCase(text, key + "=");
    if (pos == std::string::npos) return "";
    pos += key.size() + 1;
    // Quoted values may contain spaces; unquoted values end at whitespace so a
    // CLI write body is never mistaken for part of the path.
    if (pos < text.size() && text[pos] == '"') {
        size_t quote = text.find('"', pos + 1);
        if (quote != std::string::npos) return text.substr(pos + 1, quote - pos - 1);
    }
    size_t end = pos;
    while (end < text.size() && !std::isspace(static_cast<unsigned char>(text[end]))) ++end;
    return Trim(text.substr(pos, end - pos));
}

std::string BodyAfterPath(const std::string& text) {
    size_t pos = FindIgnoreCase(text, "path=");
    if (pos == std::string::npos) return "";
    pos += 5;
    if (pos < text.size() && text[pos] == '"') {
        size_t quote = text.find('"', pos + 1);
        if (quote != std::string::npos) pos = quote + 1;
    } else {
        while (pos < text.size() && !std::isspace(static_cast<unsigned char>(text[pos]))) ++pos;
    }
    return Trim(text.substr(pos));
}

std::string BackupBeforeChange(const std::wstring& path, bool exists) {
    if (!exists) return "";
    auto stamp = static_cast<unsigned long long>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count());
    std::wstring dir = JoinPath(JoinPath(ExeDirectory(), L"data"), L"backups");
    std::error_code ec;
    fs::create_directories(dir, ec);
    size_t slash = path.find_last_of(L"\\/");
    std::wstring leaf = slash == std::wstring::npos ? path : path.substr(slash + 1);
    std::wstring backup = JoinPath(dir, std::to_wstring(stamp) + L"_" + leaf + L".bak");
    fs::copy_file(path, backup, fs::copy_options::none, ec);
    if (ec) return " backup_failed=" + WideToUtf8(backup);
    return " backup=" + WideToUtf8(backup);
}

std::string RunCommand(const std::string& opRaw, const std::string& attrs, const std::string& body,
                       const FileToolConfig& config) {
    std::string op = Lower(Trim(opRaw));
    std::string error;
    auto fail = [&](const std::string& detail) {
        return "[FILE] error op=" + op + " detail=" + detail;
    };

    if (!config.enabled) return fail("local file tools are disabled in config.json");

    if (op == "list") {
        std::string raw = ReadAttrValue(attrs, "path");
        if (raw.empty()) raw = "C:\\";
        std::wstring path;
        if (!NormalizePath(raw, path, error)) return fail(error);
        std::error_code ec;
        if (!fs::exists(path, ec)) return fail("path does not exist: " + WideToUtf8(path));
        if (!fs::is_directory(path, ec)) return fail("path is a file, not a directory: " + WideToUtf8(path));
        std::vector<std::string> rows;
        size_t total = 0;
        for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
            ++total;
            if (rows.size() >= 60) continue;
            std::string name = WideToUtf8(it->path().filename().wstring());
            std::string kind = fs::is_directory(it->path(), ec) ? "dir" : "file";
            if (ec) { ec.clear(); kind = "unknown"; }
            std::string size;
            if (kind == "file") {
                uintmax_t bytes = fs::file_size(it->path(), ec);
                if (!ec) size = " size=" + FormatBytes(static_cast<uint64_t>(bytes));
                ec.clear();
            }
            rows.push_back("  " + kind + " " + name + size);
        }
        if (ec) return fail("could not enumerate directory: " + ec.message());
        std::ostringstream out;
        out << "[FILE] list path=" << WideToUtf8(path) << " entries=" << total
            << (total > rows.size() ? " (first 60 shown)" : "") << "\n";
        for (size_t i = 0; i < rows.size(); ++i) out << rows[i] << (i + 1 < rows.size() ? "\n" : "");
        return out.str();
    }

    if (op == "read") {
        std::string raw = ReadAttrValue(attrs, "path");
        if (raw.empty()) return fail("missing path attribute");
        std::wstring path;
        if (!NormalizePath(raw, path, error)) return fail(error);
        if (IsProtected(path, false) || IsSensitiveName(path))
            return fail("reading that protected path is not allowed: " + WideToUtf8(path));
        std::ifstream file(path, std::ios::binary);
        if (!file) return fail("could not open file: " + WideToUtf8(path));
        std::string contents((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        bool truncated = contents.size() > config.readMaxBytes;
        if (truncated) contents.resize(config.readMaxBytes);
        bool binary = contents.find('\0') != std::string::npos;
        std::ostringstream out;
        out << "[FILE] read path=" << WideToUtf8(path) << " bytes=" << contents.size()
            << (truncated ? " [truncated]" : "") << "\n";
        if (binary) out << "[binary content omitted]";
        else out << contents;
        return out.str();
    }

    if (op == "write") {
        if (!config.allowWrite) return fail("write operations are disabled in config.json");
        std::string raw = ReadAttrValue(attrs, "path");
        if (raw.empty()) return fail("missing path attribute");
        std::wstring path;
        if (!NormalizePath(raw, path, error)) return fail(error);
        if (IsProtected(path, true)) return fail("writing that protected path is not allowed: " + WideToUtf8(path));
        bool exists = FileExists(path);
        std::string backup = BackupBeforeChange(path, exists);
        if (!WriteFileTextAtomic(path, body, &error)) return fail(error + backup);
        return "[FILE] write path=" + WideToUtf8(path) + " bytes=" + std::to_string(body.size()) +
               (exists ? " replaced_existing=yes" : "") + backup;
    }

    if (op == "delete") {
        if (!config.allowDelete) return fail("delete operations are disabled in config.json");
        std::string raw = ReadAttrValue(attrs, "path");
        if (raw.empty()) return fail("missing path attribute");
        std::wstring path;
        if (!NormalizePath(raw, path, error)) return fail(error);
        if (IsProtected(path, true)) return fail("deleting that protected path is not allowed: " + WideToUtf8(path));
        std::error_code ec;
        if (!fs::exists(path, ec)) return fail("path does not exist: " + WideToUtf8(path));
        bool isDir = fs::is_directory(path, ec);
        if (isDir && !fs::is_empty(path, ec)) return fail("refusing recursive directory deletion: " + WideToUtf8(path));
        std::string backup = BackupBeforeChange(path, true);
        std::error_code removeError;
        if (isDir) fs::remove(path, removeError);
        else fs::remove(path, removeError);
        if (removeError) return fail("delete failed: " + removeError.message() + backup);
        return "[FILE] delete path=" + WideToUtf8(path) + (isDir ? " type=empty_dir" : " type=file") + backup;
    }

    if (op == "move") {
        if (!config.allowWrite || !config.allowDelete)
            return fail("move operations require write and delete to be enabled");
        std::string fromRaw = ReadAttrValue(attrs, "from");
        std::string toRaw = ReadAttrValue(attrs, "to");
        if (fromRaw.empty() || toRaw.empty()) return fail("move requires from= and to=");
        std::wstring from, to;
        if (!NormalizePath(fromRaw, from, error)) return fail("from: " + error);
        if (!NormalizePath(toRaw, to, error)) return fail("to: " + error);
        if (IsProtected(from, true) || IsProtected(to, true))
            return fail("moving that protected path is not allowed");
        std::error_code ec;
        if (!fs::exists(from, ec)) return fail("source does not exist: " + WideToUtf8(from));
        if (fs::exists(to, ec)) return fail("destination already exists: " + WideToUtf8(to));
        std::string backup = BackupBeforeChange(from, true);
        fs::create_directories(fs::path(to).parent_path(), ec);
        if (ec) return fail("could not create destination folder: " + ec.message());
        fs::rename(from, to, ec);
        if (ec) return fail("move failed: " + ec.message() + backup);
        return "[FILE] move from=" + WideToUtf8(from) + " to=" + WideToUtf8(to) + backup;
    }

    if (op == "mkdir") {
        if (!config.allowWrite) return fail("write operations are disabled in config.json");
        std::string raw = ReadAttrValue(attrs, "path");
        if (raw.empty()) return fail("missing path attribute");
        std::wstring path;
        if (!NormalizePath(raw, path, error)) return fail(error);
        if (IsProtected(path, true)) return fail("creating that protected path is not allowed: " + WideToUtf8(path));
        std::error_code ec;
        bool created = fs::create_directories(path, ec);
        if (ec) return fail("mkdir failed: " + ec.message());
        return "[FILE] mkdir path=" + WideToUtf8(path) + (created ? " created=yes" : " existed=yes");
    }

    return fail("unknown file operation: " + op);
}

} // namespace

std::string DriveSpaceLine() {
    ULARGE_INTEGER available = {}, total = {}, totalFree = {};
    if (!GetDiskFreeSpaceExW(L"C:\\", &available, &total, &totalFree))
        return "C: drive information is unavailable on this machine.";
    uint64_t totalBytes = total.QuadPart;
    uint64_t freeBytes = available.QuadPart;
    uint64_t usedBytes = totalBytes >= totalFree.QuadPart ? totalBytes - totalFree.QuadPart : 0;
    return "C: total=" + FormatBytes(totalBytes) + " used=" + FormatBytes(usedBytes) +
           " free=" + FormatBytes(freeBytes);
}

bool LooksLikeDriveQuestion(const std::string& text) {
    std::string low = Lower(text);
    bool drive = low.find("c drive") != std::string::npos || low.find("drive c") != std::string::npos ||
                 low.find("c:") != std::string::npos;
    bool fact = low.find("size") != std::string::npos || low.find("space") != std::string::npos ||
                low.find("free") != std::string::npos || low.find("storage") != std::string::npos ||
                low.find("disk") != std::string::npos || low.find("capacity") != std::string::npos ||
                low.find("how much") != std::string::npos || low.find("how big") != std::string::npos;
    return drive && fact;
}

bool LooksLikeFileRequest(const std::string& text) {
    static const char* words[] = {
        "file", "folder", "directory", "path", "create", "write", "edit", "change", "remove",
        "delete", "move", "rename", "mkdir", "list", "read", "save", "make a", "add a"
    };
    std::string low = " " + Lower(text) + " ";
    for (const char* word : words) {
        if (low.find(std::string(" ") + word) != std::string::npos) return true;
    }
    return false;
}

static std::string QuotePath(const std::string& path) {
    return path.find(' ') == std::string::npos ? path : "\"" + path + "\"";
}

std::string InterpretFileRequest(const std::string& text) {
    auto findPathFrom = [&](size_t from, std::string& path, size_t& end) -> bool {
        size_t slash = FindIgnoreCase(text, "c:\\", from);
        size_t forward = FindIgnoreCase(text, "c:/", from);
        size_t pos = std::min(slash, forward);
        if (pos == std::string::npos) return false;
        if (pos > 0 && text[pos - 1] == '"') {
            size_t quote = text.find('"', pos);
            if (quote != std::string::npos) {
                path = text.substr(pos, quote - pos);
                end = quote + 1;
                return true;
            }
        }
        size_t stop = pos;
        while (stop < text.size() && !std::isspace(static_cast<unsigned char>(text[stop])) &&
               text[stop] != '"' && text[stop] != ',' && text[stop] != ';') ++stop;
        path = Trim(text.substr(pos, stop - pos));
        end = stop;
        return !path.empty();
    };

    std::string low = Lower(text);
    auto has = [&](const char* word) { return low.find(word) != std::string::npos; };
    std::string first, second;
    size_t afterFirst = 0;
    bool anyPath = findPathFrom(0, first, afterFirst);
    if (!anyPath && !has("list") && !has("directory")) return "";
    if (anyPath) findPathFrom(afterFirst, second, afterFirst);

    auto bodyFrom = [&](size_t start) -> std::string {
        static const char* markers[] = { "with the text", "with text", "containing", "saying",
                                         "content:", "text:", "that says" };
        for (const char* marker : markers) {
            size_t pos = FindIgnoreCase(text, marker, start);
            if (pos == std::string::npos) continue;
            std::string body = Trim(text.substr(pos + std::strlen(marker)));
            if (body.size() >= 2 && body.front() == '"' && body.back() == '"')
                body = body.substr(1, body.size() - 2);
            return body;
        }
        return "";
    };

    if (has("delete") || has("remove") || has("erase")) {
        if (!anyPath) return "";
        return "delete path=" + QuotePath(first);
    }
    if (has("move") || has("rename")) {
        if (!anyPath || second.empty()) return "";
        return "move from=" + QuotePath(first) + " to=" + QuotePath(second);
    }
    if ((has("folder") || has("directory")) && (has("create") || has("make") || has("mkdir"))) {
        return "mkdir path=" + QuotePath(anyPath ? first : std::string("C:\\DesireeNewFolder"));
    }
    if (has("create") || has("write") || has("save") || has("make") || has("edit") ||
        has("change") || has("add")) {
        if (!anyPath) return "";
        return "write path=" + QuotePath(first) + " " + bodyFrom(afterFirst);
    }
    if (has("read") || has("open") || has("show")) {
        if (!anyPath) return "";
        return "read path=" + QuotePath(first);
    }
    if (has("list") || has("directory")) {
        return "list path=" + QuotePath(anyPath ? first : std::string("C:\\"));
    }
    return "";
}

std::string ExecuteFileCommand(const std::string& command, const FileToolConfig& config) {
    std::string text = Trim(command);
    size_t split = text.find_first_of(" \t\r\n");
    std::string op = split == std::string::npos ? text : text.substr(0, split);
    std::string rest = split == std::string::npos ? "" : Trim(text.substr(split + 1));
    std::string body = Lower(Trim(op)) == "write" ? BodyAfterPath(rest) : "";
    return RunCommand(op, rest, body, config);
}

FileToolOutcome ExecuteFileTags(std::string& reply, const FileToolConfig& config, bool userRequested) {
    FileToolOutcome outcome;
    std::vector<std::pair<size_t, size_t>> ranges;
    size_t pos = 0;
    while (true) {
        size_t begin = FindIgnoreCase(reply, "[file:", pos);
        if (begin == std::string::npos) break;
        size_t close = reply.find(']', begin + 6);
        if (close == std::string::npos) {
            ranges.push_back({ begin, reply.size() });
            outcome.ok = false;
            outcome.lines.push_back("[FILE] error op=unknown detail=unterminated file tag");
            break;
        }
        std::string attrs = reply.substr(begin + 6, close - begin - 6);
        size_t firstSpace = attrs.find_first_of(" \t");
        std::string op = firstSpace == std::string::npos ? attrs : attrs.substr(0, firstSpace);
        size_t regionEnd = close + 1;
        std::string body;
        if (Lower(Trim(op)) == "write") {
            size_t bodyEnd = FindIgnoreCase(reply, "[/file]", close + 1);
            if (bodyEnd == std::string::npos) {
                bodyEnd = close + 1;
                outcome.ok = false;
                outcome.lines.push_back("[FILE] error op=write detail=missing [/file] closing tag");
            } else {
                body = reply.substr(close + 1, bodyEnd - close - 1);
                regionEnd = bodyEnd + std::string("[/file]").size();
            }
        }

        outcome.attempted = true;
        if (!config.enabled) {
            outcome.ok = false;
            outcome.lines.push_back("[FILE] error op=" + Lower(Trim(op)) +
                                    " detail=local file tools are disabled in config.json");
        } else if (!userRequested) {
            outcome.ok = false;
            outcome.lines.push_back("[FILE] error op=" + Lower(Trim(op)) +
                                    " detail=user did not ask for a file operation");
        } else {
            std::string line = RunCommand(op, attrs, body, config);
            outcome.lines.push_back(line);
            if (line.find("[FILE] error ") == 0) outcome.ok = false;
        }
        ranges.push_back({ begin, regionEnd });
        pos = regionEnd;
    }

    for (size_t i = ranges.size(); i-- > 0;) {
        reply.erase(ranges[i].first, ranges[i].second - ranges[i].first);
    }
    reply = Trim(reply);
    return outcome;
}

} // namespace ds
