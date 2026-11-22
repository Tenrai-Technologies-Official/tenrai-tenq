// tenq_cuda [test|bench|prod2g] [checks] [attempts]
#include "tenq_tool.hpp"
#include <cuda.h>
#include <nvrtc.h>
#include <algorithm>
#include <cstdlib>

namespace {

void ck(CUresult r, const char *what) {
    if (r != CUDA_SUCCESS) {
        const char *text = nullptr;
        cuGetErrorString(r, &text);
        throw std::runtime_error(std::string(what) + ": " + (text ? text : "CUDA error"));
    }
}

const char *TYPES = "typedef unsigned char uint8_t;\ntypedef unsigned int uint32_t;\ntypedef unsigned long long uint64_t;\n";

struct Kernels {
    CUmodule module = nullptr;
    CUfunction build = nullptr, seed = nullptr, search = nullptr, finish = nullptr;
};

Kernels compile(const std::string &source, int major, int minor, bool light) {
    nvrtcProgram program;
    const std::string text = TYPES + source;
    if (nvrtcCreateProgram(&program, text.c_str(), "tenq_cuda.cu", 0, nullptr, nullptr) != NVRTC_SUCCESS)
        throw std::runtime_error("NVRTC cannot create the program");
    const std::string arch = "--gpu-architecture=sm_" + std::to_string(major) + std::to_string(minor);
    const char *options[] = {arch.c_str(), light ? "-DTENQ_LIGHT=1" : "-DTENQ_LIGHT=0"};
    const nvrtcResult built = nvrtcCompileProgram(program, 2, options);
    if (built != NVRTC_SUCCESS) {
        size_t size = 0;
        nvrtcGetProgramLogSize(program, &size);
        std::string log(size, '\0');
        nvrtcGetProgramLog(program, &log[0]);
        nvrtcDestroyProgram(&program);
        throw std::runtime_error("NVRTC cannot build the TenQ kernel: " + log);
    }
    size_t size = 0;
    nvrtcGetCUBINSize(program, &size);
    std::vector<char> cubin(size);
    nvrtcGetCUBIN(program, cubin.data());
    nvrtcDestroyProgram(&program);
    Kernels k;
    ck(cuModuleLoadData(&k.module, cubin.data()), "load module");
    ck(cuModuleGetFunction(&k.seed, k.module, "tenq_seed"), "tenq_seed");
    ck(cuModuleGetFunction(&k.search, k.module, "tenq_search"), "tenq_search");
    ck(cuModuleGetFunction(&k.finish, k.module, "tenq_final"), "tenq_final");
    ck(cuModuleGetFunction(&k.build, k.module, "tenq_build"), "tenq_build");
    return k;
}

struct Buffer {
    CUdeviceptr ptr = 0;
    size_t bytes = 0;
    explicit Buffer(size_t n) : bytes(n) { ck(cuMemAlloc(&ptr, n), "allocate"); }
    ~Buffer() { cuMemFree(ptr); }
    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;
    template <class T> void put(const std::vector<T> &v) { ck(cuMemcpyHtoD(ptr, v.data(), v.size() * sizeof(T)), "upload"); }
    template <class T> void put(const T *p, size_t n) { ck(cuMemcpyHtoD(ptr, p, n * sizeof(T)), "upload"); }
    template <class T> std::vector<T> get(size_t n) const {
        std::vector<T> v(n);
        ck(cuMemcpyDtoH(v.data(), ptr, n * sizeof(T)), "download");
        return v;
    }
};

void launch(CUfunction f, unsigned blocks, unsigned threads, std::vector<void *> args) {
    ck(cuLaunchKernel(f, blocks, 1, 1, threads, 1, 1, 0, nullptr, args.data(), nullptr), "launch");
}

void attempts(const Kernels &k, const tool::Epoch &e, bool light, const Buffer &table, const Buffer &job,
              const Buffer &prefix, const Buffer &target, uint64_t start, uint32_t count, Buffer &seeds,
              Buffer &records, Buffer &values, Buffer &found) {
    uint32_t mask = e.item_mask(), rounds = e.p.rounds, profile = e.id, cmask = e.cache_mask(), reads = e.p.node_reads;
    uint64_t sa = e.sa(), sb = e.sb();
    CUdeviceptr t = table.ptr, j = job.ptr, pf = prefix.ptr, tg = target.ptr, s = seeds.ptr, r = records.ptr,
                v = values.ptr, f = found.ptr;
    ck(cuMemsetD32(found.ptr, 0, 1), "clear");
    launch(k.seed, (count + 127) / 128, 128, {&j, &start, &count, &s});
    if (light)
        launch(k.search, (count + 3) / 4, 128, {&t, &cmask, &sa, &sb, &reads, &mask, &rounds, &s, &pf, &r, &count});
    else
        launch(k.search, (count + 3) / 4, 128, {&t, &mask, &rounds, &s, &pf, &r, &count});
    launch(k.finish, (count + 127) / 128, 128, {&r, &pf, &profile, &count, &tg, &v, &f});
    ck(cuCtxSynchronize(), "attempts");
}

int run(int argc, char **argv) {
    const std::string name = argc > 1 ? argv[1] : "test";
    const uint32_t id = tool::profile_of(name);
    const bool production = id == TENQ_PROFILE_PROD2G;
    const unsigned checks = argc > 2 ? (unsigned)std::strtoul(argv[2], nullptr, 10) : (production ? 32 : 512);
    const uint32_t batch = argc > 3 ? (uint32_t)std::strtoul(argv[3], nullptr, 10) : (production ? 262144 : 65536);
    if (cuInit(0) != CUDA_SUCCESS) {
        std::printf("NOT_TESTED: no CUDA driver\n");
        return 77;
    }
    int devices = 0;
    if (cuDeviceGetCount(&devices) != CUDA_SUCCESS || devices == 0) {
        std::printf("NOT_TESTED: no CUDA device\n");
        return 77;
    }
    CUdevice device;
    ck(cuDeviceGet(&device, 0), "device");
    char label[256] = {};
    cuDeviceGetName(label, sizeof label, device);
    int major = 0, minor = 0;
    cuDeviceGetAttribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, device);
    cuDeviceGetAttribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, device);
    CUcontext context;
    ck(cuDevicePrimaryCtxRetain(&context, device), "context");
    // The CUDA context must outlive the device buffers.
    struct Release {
        CUdevice device;
        ~Release() { cuDevicePrimaryCtxRelease(device); }
    } release{device};
    ck(cuCtxSetCurrent(context), "context");

    double started = tool::seconds();
    const tool::Epoch e(id, 7, !production);
    std::printf("%s (sm_%d%d), profile %s, epoch 7: tables on the CPU in %.1f s\n", label, major, minor, name.c_str(),
                tool::seconds() - started);
    const std::string source = tool::kernel_source(TENQ_CUDA_KERNEL, e.seed);
    started = tool::seconds();
    const Kernels full = compile(source, major, minor, false), light = compile(source, major, minor, true);
    std::printf("  kernels built in %.1f s\n", tool::seconds() - started);

    Buffer cache(e.cache.size() * 4), data(tenq_dataset_words(id) * 4);
    cache.put(e.cache);
    started = tool::seconds();
    const uint32_t nodes = (uint32_t)(tenq_dataset_words(id) / 32);
    for (uint32_t first = 0; first < nodes; first += 1u << 20) {
        uint32_t count = std::min(nodes - first, 1u << 20), cmask = e.cache_mask(), reads = e.p.node_reads;
        uint64_t sa = e.sa(), sb = e.sb();
        CUdeviceptr c = cache.ptr, out = data.ptr + (size_t)first * 128;
        launch(full.build, (2 * count + 255) / 256, 256, {&c, &cmask, &sa, &sb, &reads, &first, &count, &out});
    }
    ck(cuCtxSynchronize(), "dataset");
    std::printf("  dataset built on the GPU in %.1f s\n", tool::seconds() - started);
    unsigned bad = 0;
    if (!production) {
        bad += data.get<uint32_t>(e.data.size()) != e.data;
        std::printf("  dataset %s the CPU's\n", bad ? "DIFFERS from" : "equals");
    } else {
        const auto words = data.get<uint32_t>(tenq_dataset_words(id));
        unsigned differ = 0;
        uint32_t node[32];
        for (uint32_t i = 0; i < 4096; i++) {
            const uint32_t index = (uint32_t)(((uint64_t)i * 0x9e3779b9u) % nodes);
            tenq_dataset_node_checked(id, e.cache.data(), e.cache.size(), e.seed, index, node);
            differ += std::memcmp(node, &words[(size_t)index * 32], 128) != 0;
        }
        std::printf("  4096 dataset nodes: %u differ from the CPU\n", differ);
        bad += differ;
    }

    uint8_t pre[TENQ_POW_PREIMAGE_BYTES];
    tool::fixture(pre);
    Buffer job(42 * 8), prefix(50 * 8), target(32);
    job.put(tool::job(pre));
    prefix.put(tool::prefix());
    const uint32_t room = std::max<uint32_t>(batch, std::max(checks, 16u));
    Buffer seeds((size_t)room * 64), records((size_t)room * (16 + 512 + 256) * 4), values((size_t)room * 32), found(4);
    std::vector<uint8_t> easy(32, 0xff), hard(32, 0);
    target.put(easy);
    attempts(full, e, false, data, job, prefix, target, 0, checks, seeds, records, values, found);
    const auto checked = values.get<uint32_t>((size_t)checks * 8);
    unsigned differ = tool::compare(e, pre, 0, checked, checks);
    std::printf("  %u full values: %u differ from the CPU\n", checks, differ);
    tool::print_digest(name, checked, checks);
    bad += differ;
    attempts(light, e, true, cache, job, prefix, target, 1u << 30, 16, seeds, records, values, found);
    differ = tool::compare(e, pre, 1u << 30, values.get<uint32_t>(16 * 8), 16);
    std::printf("  16 light values: %u differ from the CPU\n", differ);
    bad += differ;

    target.put(hard);
    double best = 1e30;
    for (int rep = 0; rep < 3; rep++) {
        started = tool::seconds();
        attempts(full, e, false, data, job, prefix, target, (uint64_t)rep * batch, batch, seeds, records, values, found);
        best = std::min(best, tool::seconds() - started);
    }
    std::printf("  full hash: %.1f kH/s over %u attempts\n", batch / best / 1000.0, batch);
    cuModuleUnload(full.module);
    cuModuleUnload(light.module);
    std::printf(bad ? "MISMATCH\n" : "bit-exact\n");
    return bad ? 1 : 0;
}

} // namespace

int main(int argc, char **argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception &error) {
        std::printf("error: %s\n", error.what());
        return 1;
    }
}
