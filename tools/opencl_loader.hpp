#pragma once
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define TENQ_CL_CALL __stdcall
#else
#include <dlfcn.h>
#define TENQ_CL_CALL
#endif
namespace tenqcl {
using Int = int32_t;
using Uint = uint32_t;
using Ulong = uint64_t;
using Bits = uint64_t;
using Bool = uint32_t;
struct Platform_;
using Platform = Platform_ *;
struct Device_;
using Device = Device_ *;
struct Context_;
using Context = Context_ *;
struct Queue_;
using Queue = Queue_ *;
struct Mem_;
using Mem = Mem_ *;
struct Program_;
using Program = Program_ *;
struct Kernel_;
using Kernel = Kernel_ *;
struct Event_;
using Event = Event_ *;
using ContextNotify = void(TENQ_CL_CALL *)(const char *, const void *, size_t, void *);
using BuildNotify = void(TENQ_CL_CALL *)(Program, void *);
struct Api {
#if defined(_WIN32)
    HMODULE h = nullptr;
#else
    void *h = nullptr;
#endif
#define F(n, r, a)                                                                                 \
    using n##Fn = r(TENQ_CL_CALL *) a;                                                             \
    n##Fn n = nullptr;
    F(clGetPlatformIDs, Int, (Uint, Platform *, Uint *))
    F(clGetDeviceIDs, Int, (Platform, Bits, Uint, Device *, Uint *))
    F(clGetDeviceInfo, Int, (Device, Uint, size_t, void *, size_t *))
    F(clCreateContext, Context,
      (const intptr_t *, Uint, const Device *, ContextNotify, void *, Int *))
    F(clReleaseContext, Int, (Context))
    F(clCreateCommandQueue, Queue, (Context, Device, Bits, Int *))
    F(clReleaseCommandQueue, Int, (Queue))
    F(clCreateBuffer, Mem, (Context, Bits, size_t, void *, Int *))
    F(clReleaseMemObject, Int, (Mem))
    F(clCreateProgramWithSource, Program, (Context, Uint, const char **, const size_t *, Int *))
    F(clBuildProgram, Int, (Program, Uint, const Device *, const char *, BuildNotify, void *))
    F(clGetProgramBuildInfo, Int, (Program, Device, Uint, size_t, void *, size_t *))
    F(clReleaseProgram, Int, (Program))
    F(clCreateKernel, Kernel, (Program, const char *, Int *))
    F(clReleaseKernel, Int, (Kernel))
    F(clSetKernelArg, Int, (Kernel, Uint, size_t, const void *))
    F(clEnqueueWriteBuffer, Int,
      (Queue, Mem, Bool, size_t, size_t, const void *, Uint, const Event *, Event *))
    F(clEnqueueReadBuffer, Int,
      (Queue, Mem, Bool, size_t, size_t, void *, Uint, const Event *, Event *))
    F(clEnqueueNDRangeKernel, Int,
      (Queue, Kernel, Uint, const size_t *, const size_t *, const size_t *, Uint, const Event *,
       Event *))
    F(clFinish, Int, (Queue))
#undef F
    template <class T> void sym(T &o, const char *n) {
#if defined(_WIN32)
        o = reinterpret_cast<T>(GetProcAddress(h, n));
#else
        o = reinterpret_cast<T>(dlsym(h, n));
#endif
        if (!o)
            throw std::runtime_error(std::string("missing OpenCL symbol ") + n);
    }
    Api() {
#if defined(_WIN32)
        h = LoadLibraryA("OpenCL.dll");
#elif defined(__APPLE__)
        h = dlopen("/System/Library/Frameworks/OpenCL.framework/OpenCL", RTLD_NOW | RTLD_LOCAL);
#else
        h = dlopen("libOpenCL.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!h)
            h = dlopen("libOpenCL.so", RTLD_NOW | RTLD_LOCAL);
#endif
        if (!h)
            throw std::runtime_error("OpenCL loader unavailable");
#define L(n) sym(n, #n)
        L(clGetPlatformIDs);
        L(clGetDeviceIDs);
        L(clGetDeviceInfo);
        L(clCreateContext);
        L(clReleaseContext);
        L(clCreateCommandQueue);
        L(clReleaseCommandQueue);
        L(clCreateBuffer);
        L(clReleaseMemObject);
        L(clCreateProgramWithSource);
        L(clBuildProgram);
        L(clGetProgramBuildInfo);
        L(clReleaseProgram);
        L(clCreateKernel);
        L(clReleaseKernel);
        L(clSetKernelArg);
        L(clEnqueueWriteBuffer);
        L(clEnqueueReadBuffer);
        L(clEnqueueNDRangeKernel);
        L(clFinish);
#undef L
    }
    ~Api() {
        if (h) {
#if defined(_WIN32)
            FreeLibrary(h);
#else
            dlclose(h);
#endif
        }
    }
};
inline void ck(Int e, const char *w) {
    if (e)
        throw std::runtime_error(std::string(w) + " OpenCL=" + std::to_string(e));
}
inline std::vector<Device> devices(Api &a) {
    Uint np = 0;
    Int e = a.clGetPlatformIDs(0, nullptr, &np);
    if (e == -1001 || np == 0)
        return {};
    ck(e, "platform count");
    std::vector<Platform> ps(np);
    ck(a.clGetPlatformIDs(np, ps.data(), nullptr), "platforms");
    std::vector<Device> out;
    for (auto p : ps) {
        Uint n = 0;
        e = a.clGetDeviceIDs(p, 0xffffffffULL, 0, nullptr, &n);
        if (e == -1 || !n)
            continue;
        ck(e, "device count");
        size_t z = out.size();
        out.resize(z + n);
        ck(a.clGetDeviceIDs(p, 0xffffffffULL, n, out.data() + z, nullptr), "devices");
    }
    return out;
}
inline std::string name(Api &a, Device d) {
    size_t n = 0;
    ck(a.clGetDeviceInfo(d, 0x102b, 0, nullptr, &n), "name size");
    std::string s(n, '\0');
    ck(a.clGetDeviceInfo(d, 0x102b, n, s.data(), nullptr), "name");
    if (!s.empty() && s.back() == 0)
        s.pop_back();
    return s;
}
} // namespace tenqcl
