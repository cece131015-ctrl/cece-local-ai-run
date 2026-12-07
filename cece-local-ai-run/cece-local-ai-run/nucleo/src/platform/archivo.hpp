// nucleo/src/platform/archivo.hpp - acceso a los GGUF: mapeado (el sistema trae del SSD lo que se toca) y lectura
// directa de trozos (la despensa lee un experto suelto sin mapear nada).
#pragma once

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace cece::nucleo {

namespace fs = std::filesystem;

class Archivo {
  public:
    Archivo() = default;
    explicit Archivo(const fs::path & ruta) { abrir(ruta); }
    Archivo(const Archivo &) = delete;
    Archivo & operator=(const Archivo &) = delete;
    ~Archivo() { cerrar(); }

    void abrir(const fs::path & ruta) {
        cerrar();
        ruta_ = ruta;
#if defined(_WIN32)
        h_ = CreateFileW(ruta.wstring().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) throw std::runtime_error("no se puede abrir " + ruta.string());
        LARGE_INTEGER t;
        GetFileSizeEx(h_, &t);
        tam_ = (uint64_t) t.QuadPart;
#else
        fd_ = ::open(ruta.c_str(), O_RDONLY);
        if (fd_ < 0) throw std::runtime_error("no se puede abrir " + ruta.string());
        struct stat st {};
        fstat(fd_, &st);
        tam_ = (uint64_t) st.st_size;
#endif
    }

    // Mapea el archivo entero (solo lectura).  Las páginas llegan del SSD cuando se tocan.
    const uint8_t * mapear() {
        if (base_) return base_;
        if (tam_ == 0) return nullptr;
#if defined(_WIN32)
        map_ = CreateFileMappingW(h_, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!map_) throw std::runtime_error("no se puede mapear " + ruta_.string());
        base_ = (const uint8_t *) MapViewOfFile(map_, FILE_MAP_READ, 0, 0, 0);
#else
        void * p = mmap(nullptr, tam_, PROT_READ, MAP_SHARED, fd_, 0);
        if (p == MAP_FAILED) throw std::runtime_error("no se puede mapear " + ruta_.string());
        base_ = (const uint8_t *) p;
#endif
        return base_;
    }

    // Lee `n` bytes desde `off` (sin pasar por el mapeado).  Devuelve false si no pudo.
    bool leer(uint64_t off, void * dst, uint64_t n) const {
        uint8_t * d = (uint8_t *) dst;
        while (n > 0) {
#if defined(_WIN32)
            OVERLAPPED ov {};
            ov.Offset = (DWORD) (off & 0xffffffffu);
            ov.OffsetHigh = (DWORD) (off >> 32);
            DWORD leidos = 0;
            const DWORD pedir = (DWORD) std::min<uint64_t>(n, 1u << 30);
            if (!ReadFile(h_, d, pedir, &leidos, &ov) || leidos == 0) return false;
#else
            const ssize_t leidos = ::pread(fd_, d, (size_t) std::min<uint64_t>(n, 1u << 30), (off_t) off);
            if (leidos <= 0) return false;
#endif
            d += leidos;
            off += (uint64_t) leidos;
            n -= (uint64_t) leidos;
        }
        return true;
    }

    // Pide al sistema que vaya trayendo una zona del mapeado (lectura anticipada).
    void anticipar(uint64_t off, uint64_t n) const {
        if (!base_ || n == 0) return;
#if defined(_WIN32)
        WIN32_MEMORY_RANGE_ENTRY r { (PVOID) (base_ + off), (SIZE_T) n };
        using Fn = BOOL(WINAPI *)(HANDLE, ULONG_PTR, PWIN32_MEMORY_RANGE_ENTRY, ULONG);
        static Fn fn = (Fn) (void *) GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "PrefetchVirtualMemory");
        if (fn) fn(GetCurrentProcess(), 1, &r, 0);
#else
        const uint64_t pag = 4096;
        const uint64_t ini = off & ~(pag - 1);
        madvise((void *) (base_ + ini), (size_t) (n + (off - ini)), MADV_WILLNEED);
#endif
    }

    uint64_t tam() const { return tam_; }
#if !defined(_WIN32)
    int fd() const { return fd_; }
#else
    int fd() const { return -1; }
#endif
    const fs::path & ruta() const { return ruta_; }
    const uint8_t * base() const { return base_; }

    void cerrar() {
#if defined(_WIN32)
        if (base_) UnmapViewOfFile(base_);
        if (map_) CloseHandle(map_);
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        map_ = nullptr;
        h_ = INVALID_HANDLE_VALUE;
#else
        if (base_) munmap((void *) base_, tam_);
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
#endif
        base_ = nullptr;
        tam_ = 0;
    }

  private:
    fs::path ruta_;
    uint64_t tam_ = 0;
    const uint8_t * base_ = nullptr;
#if defined(_WIN32)
    HANDLE h_ = INVALID_HANDLE_VALUE, map_ = nullptr;
#else
    int fd_ = -1;
#endif
};

}  // namespace cece::nucleo
