#include "Util.h"
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <filesystem>
#include <sstream>
#include <system_error>

#pragma comment(lib, "windowscodecs.lib")

namespace ds {

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

bool ReadFileText(const std::wstring& path, std::string& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

static void EnsureParentDirectory(const std::wstring& path) {
    std::error_code error;
    std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, error);
}

bool WriteFileTextAtomic(const std::wstring& path, const std::string& contents, std::string* error) {
    EnsureParentDirectory(path);
    std::wstring temp = path + L".tmp";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        if (!file) {
            if (error) *error = "could not open " + WideToUtf8(temp) + " for writing";
            return false;
        }
        file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        if (!file) {
            if (error) *error = "write failed for " + WideToUtf8(temp);
            return false;
        }
    }
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (error) *error = "could not replace " + WideToUtf8(path);
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

bool FileExists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::wstring ExeDirectory() {
    wchar_t buffer[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    std::wstring path(buffer);
    size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(0, slash);
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) return name;
    if (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) return dir + name;
    return dir + L"\\" + name;
}

std::wstring FindUpward(const std::wstring& startDirectory, const std::wstring& fileName, int maxLevels) {
    std::wstring directory = startDirectory;
    for (int level = 0; level <= maxLevels; ++level) {
        std::wstring candidate = JoinPath(directory, fileName);
        if (FileExists(candidate)) return candidate;
        size_t slash = directory.find_last_of(L"\\/");
        if (slash == std::wstring::npos || slash == 0) break;
        directory = directory.substr(0, slash);
    }
    return L"";
}

static const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string Base64Encode(const std::vector<uint8_t>& bytes) {
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        uint32_t v = static_cast<uint32_t>(bytes[i]) << 16;
        if (i + 1 < bytes.size()) v |= static_cast<uint32_t>(bytes[i + 1]) << 8;
        if (i + 2 < bytes.size()) v |= bytes[i + 2];
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(i + 1 < bytes.size() ? kB64[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < bytes.size() ? kB64[v & 63] : '=');
    }
    return out;
}

std::string StringToLower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string Trim(const std::string& text) {
    size_t a = 0, b = text.size();
    while (a < b && std::isspace(static_cast<unsigned char>(text[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(text[b - 1]))) --b;
    return text.substr(a, b - a);
}

std::string ReplaceAll(std::string text, const std::string& from, const std::string& to) {
    if (from.empty()) return text;
    size_t pos = 0;
    while ((pos = text.find(from, pos)) != std::string::npos) {
        text.replace(pos, from.size(), to);
        pos += to.size();
    }
    return text;
}

std::string CurrentTimeString() {
    std::time_t t = std::time(nullptr);
    std::tm local = {};
    localtime_s(&local, &t);
    char buffer[32] = {};
    std::strftime(buffer, sizeof(buffer), "%I:%M %p", &local);
    return buffer;
}

std::string NowStamp() {
    std::time_t t = std::time(nullptr);
    std::tm local = {};
    localtime_s(&local, &t);
    char buffer[48] = {};
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &local);
    return buffer;
}

bool SaveBytes(const std::wstring& path, const std::vector<uint8_t>& bytes) {
    EnsureParentDirectory(path);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = bytes.empty() || WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    CloseHandle(file);
    return ok != FALSE;
}

static uint32_t Crc32(const uint8_t* data, size_t len) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

static void AppendChunk(std::vector<uint8_t>& png, const char* type, const std::vector<uint8_t>& payload) {
    uint8_t len[4] = {
        static_cast<uint8_t>((payload.size() >> 24) & 0xFF), static_cast<uint8_t>((payload.size() >> 16) & 0xFF),
        static_cast<uint8_t>((payload.size() >> 8) & 0xFF),  static_cast<uint8_t>(payload.size() & 0xFF)
    };
    png.insert(png.end(), len, len + 4);
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), payload.begin(), payload.end());
    std::vector<uint8_t> crcData(type, type + 4);
    crcData.insert(crcData.end(), payload.begin(), payload.end());
    uint32_t crc = Crc32(crcData.data(), crcData.size());
    png.push_back(static_cast<uint8_t>((crc >> 24) & 0xFF));
    png.push_back(static_cast<uint8_t>((crc >> 16) & 0xFF));
    png.push_back(static_cast<uint8_t>((crc >> 8) & 0xFF));
    png.push_back(static_cast<uint8_t>(crc & 0xFF));
}

static bool EncodePngWic(const std::vector<uint8_t>& rgba, int width, int height, std::vector<uint8_t>& out) {
    using Microsoft::WRL::ComPtr;
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool uninitialize = SUCCEEDED(co) && co != S_FALSE;
    if (co == RPC_E_CHANGED_MODE) {
        co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        uninitialize = SUCCEEDED(co) && co != S_FALSE;
    }
    if (FAILED(co)) return false;

    bool ok = false;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IStream> stream;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, 0);
    do {
        if (!memory) break;
        if (FAILED(CreateStreamOnHGlobal(memory, FALSE, &stream))) break;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory)))) break;
        if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))) break;
        if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) break;
        if (FAILED(encoder->CreateNewFrame(&frame, nullptr))) break;
        if (FAILED(frame->Initialize(nullptr))) break;
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppRGBA;
        if (FAILED(frame->SetPixelFormat(&format))) break;
        if (FAILED(frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height)))) break;
        if (FAILED(frame->WritePixels(static_cast<UINT>(height), static_cast<UINT>(width) * 4,
                                      static_cast<UINT>(static_cast<size_t>(width) * height * 4),
                                      const_cast<uint8_t*>(rgba.data())))) break;
        if (FAILED(frame->Commit())) break;
        if (FAILED(encoder->Commit())) break;
        stream.Reset();
        SIZE_T size = GlobalSize(memory);
        void* pointer = GlobalLock(memory);
        if (!pointer) break;
        out.assign(static_cast<const uint8_t*>(pointer), static_cast<const uint8_t*>(pointer) + size);
        GlobalUnlock(memory);
        ok = !out.empty();
    } while (false);

    stream.Reset(); frame.Reset(); encoder.Reset(); factory.Reset();
    if (memory) GlobalFree(memory);
    if (uninitialize) CoUninitialize();
    return ok;
}

std::vector<uint8_t> EncodePng(const std::vector<uint8_t>& rgba, int width, int height) {
    std::vector<uint8_t> raw;
    raw.reserve(static_cast<size_t>(width * 4 + 1) * height);
    for (int y = 0; y < height; ++y) {
        raw.push_back(0); // filter type: none
        const uint8_t* row = rgba.data() + static_cast<size_t>(y) * width * 4;
        raw.insert(raw.end(), row, row + static_cast<size_t>(width) * 4);
    }

    std::vector<uint8_t> deflate;
    deflate.push_back(0x78); deflate.push_back(0x01); // zlib header, no compression
    for (size_t offset = 0; offset < raw.size(); offset += 65535) {
        size_t len = std::min<size_t>(65535, raw.size() - offset);
        deflate.push_back(offset + len >= raw.size() ? 0x01 : 0x00); // final stored block
        deflate.push_back(static_cast<uint8_t>(len & 0xFF));
        deflate.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
        uint16_t inv = static_cast<uint16_t>(~len);
        deflate.push_back(static_cast<uint8_t>(inv & 0xFF));
        deflate.push_back(static_cast<uint8_t>((inv >> 8) & 0xFF));
        deflate.insert(deflate.end(), raw.begin() + offset, raw.begin() + offset + len);
    }
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
    uint32_t adler = (b << 16) | a;
    deflate.push_back(static_cast<uint8_t>((adler >> 24) & 0xFF));
    deflate.push_back(static_cast<uint8_t>((adler >> 16) & 0xFF));
    deflate.push_back(static_cast<uint8_t>((adler >> 8) & 0xFF));
    deflate.push_back(static_cast<uint8_t>(adler & 0xFF));

    std::vector<uint8_t> png = { 137, 80, 78, 71, 13, 10, 26, 10 };
    std::vector<uint8_t> ihdr;
    auto put32 = [&](uint32_t v) {
        ihdr.push_back(static_cast<uint8_t>((v >> 24) & 0xFF)); ihdr.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        ihdr.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));  ihdr.push_back(static_cast<uint8_t>(v & 0xFF));
    };
    put32(static_cast<uint32_t>(width)); put32(static_cast<uint32_t>(height));
    ihdr.push_back(8); ihdr.push_back(6); ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
    AppendChunk(png, "IHDR", ihdr);
    AppendChunk(png, "IDAT", deflate);
    AppendChunk(png, "IEND", {});
    return png;
}

std::vector<uint8_t> CaptureDesktopPng(int maxWidth, std::string* error) {
    int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (w <= 0 || h <= 0) { if (error) *error = "virtual screen has no size"; return {}; }

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, bitmap);
    if (!BitBlt(mem, 0, 0, w, h, screen, x, y, SRCCOPY | CAPTUREBLT)) {
        if (error) *error = "BitBlt failed";
        SelectObject(mem, old); DeleteObject(bitmap); DeleteDC(mem); ReleaseDC(nullptr, screen);
        return {};
    }

    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h; // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    std::vector<uint8_t> bgra(static_cast<size_t>(w) * h * 4);
    if (!GetDIBits(mem, bitmap, 0, h, bgra.data(), &info, DIB_RGB_COLORS)) {
        if (error) *error = "GetDIBits failed";
        SelectObject(mem, old); DeleteObject(bitmap); DeleteDC(mem); ReleaseDC(nullptr, screen);
        return {};
    }
    SelectObject(mem, old); DeleteObject(bitmap); DeleteDC(mem); ReleaseDC(nullptr, screen);

    int outW = w, outH = h;
    if (maxWidth > 0 && w > maxWidth) {
        outW = maxWidth;
        outH = std::max(1, h * maxWidth / w);
    }
    std::vector<uint8_t> rgba(static_cast<size_t>(outW) * outH * 4);
    for (int oy = 0; oy < outH; ++oy) {
        int sy = oy * h / outH;
        for (int ox = 0; ox < outW; ++ox) {
            int sx = ox * w / outW;
            uint8_t* dst = rgba.data() + (static_cast<size_t>(oy) * outW + ox) * 4;
            const uint8_t* src = bgra.data() + (static_cast<size_t>(sy) * w + sx) * 4;
            dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = 255;
        }
    }
    std::vector<uint8_t> png;
    if (!EncodePngWic(rgba, outW, outH, png)) png = EncodePng(rgba, outW, outH);
    return png;
}

} // namespace ds
