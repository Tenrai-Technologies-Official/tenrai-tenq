// tenq_opencl [devices] [--device N] [--profile test|bench|prod2g] [--checks N] [--count N] [--subgroups|--emulate]
#include "opencl_loader.hpp"
#include "tenq_tool.hpp"
#include <algorithm>
#include <cstdlib>

namespace {

constexpr unsigned RECORD = 16 + 512 + 256;

struct Run {
    tenqcl::Api &api;
    tenqcl::Context context;
    tenqcl::Queue queue;
    tenqcl::Device device;

    tenqcl::Mem buffer(size_t bytes) {
        tenqcl::Int e = 0;
        tenqcl::Mem m = api.clCreateBuffer(context, 1, bytes, nullptr, &e);
        tenqcl::ck(e, "buffer");
        return m;
    }
    void put(tenqcl::Mem m, const void *data, size_t bytes) {
        tenqcl::ck(api.clEnqueueWriteBuffer(queue, m, 1, 0, bytes, data, 0, nullptr, nullptr), "write");
    }
    template <class T> std::vector<T> get(tenqcl::Mem m, size_t count) {
        std::vector<T> v(count);
        tenqcl::ck(api.clEnqueueReadBuffer(queue, m, 1, 0, count * sizeof(T), v.data(), 0, nullptr, nullptr), "read");
        return v;
    }
    struct Arg {
        size_t size;
        const void *value;
    };
    void launch(tenqcl::Kernel k, size_t items, size_t group, std::initializer_list<Arg> args) {
        tenqcl::Uint index = 0;
        for (const Arg &arg : args) tenqcl::ck(api.clSetKernelArg(k, index++, arg.size, arg.value), "argument");
        tenqcl::ck(api.clEnqueueNDRangeKernel(queue, k, 1, nullptr, &items, &group, 0, nullptr, nullptr), "launch");
    }
    tenqcl::Program build(const std::string &source, const std::string &options) {
        tenqcl::Int e = 0;
        const char *text = source.c_str();
        const size_t length = source.size();
        tenqcl::Program program = api.clCreateProgramWithSource(context, 1, &text, &length, &e);
        tenqcl::ck(e, "program");
        if (api.clBuildProgram(program, 1, &device, options.c_str(), nullptr, nullptr)) {
            size_t size = 0;
            api.clGetProgramBuildInfo(program, device, 0x1183, 0, nullptr, &size);
            std::string log(size, '\0');
            if (size) api.clGetProgramBuildInfo(program, device, 0x1183, size, &log[0], nullptr);
            throw std::runtime_error("the TenQ kernel does not build:\n" + log);
        }
        return program;
    }
    tenqcl::Kernel kernel(tenqcl::Program program, const char *name) {
        tenqcl::Int e = 0;
        tenqcl::Kernel k = api.clCreateKernel(program, name, &e);
        tenqcl::ck(e, name);
        return k;
    }
};

int run(int argc, char **argv) {
    tenqcl::Api api;
    const auto devices = tenqcl::devices(api);
    if (argc > 1 && std::string(argv[1]) == "devices") {
        for (size_t i = 0; i < devices.size(); i++) std::printf("%zu: %s\n", i, tenqcl::name(api, devices[i]).c_str());
        return devices.empty() ? 77 : 0;
    }
    if (devices.empty()) {
        std::printf("NOT_TESTED: no OpenCL device\n");
        return 77;
    }
    size_t index = 0;
    std::string name = "test", mode = "OpenCL 1.2";
    unsigned checks = 0;
    uint32_t batch = 0;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--subgroups") mode = "sub-groups";
        else if (a == "--emulate") mode = "emulated sub-groups";
        else if (i + 1 >= argc) throw std::runtime_error("missing value of " + a);
        else if (a == "--device") index = std::strtoul(argv[++i], nullptr, 10);
        else if (a == "--profile") name = argv[++i];
        else if (a == "--checks") checks = (unsigned)std::strtoul(argv[++i], nullptr, 10);
        else if (a == "--count") batch = (uint32_t)std::strtoul(argv[++i], nullptr, 10);
        else throw std::runtime_error("unknown option " + a);
    }
    if (index >= devices.size()) throw std::runtime_error("no OpenCL device " + std::to_string(index));
    const uint32_t id = tool::profile_of(name);
    const bool production = id == TENQ_PROFILE_PROD2G;
    if (!checks) checks = production ? 32 : 512;
    if (!batch) batch = production ? 262144 : 65536;

    double started = tool::seconds();
    const tool::Epoch e(id, 7, !production);
    std::printf("%s, profile %s, epoch 7, %s: tables on the CPU in %.1f s\n", tenqcl::name(api, devices[index]).c_str(),
                name.c_str(), mode.c_str(), tool::seconds() - started);
    tenqcl::Int err = 0;
    tenqcl::Device device = devices[index];
    tenqcl::Context context = api.clCreateContext(nullptr, 1, &device, nullptr, nullptr, &err);
    tenqcl::ck(err, "context");
    tenqcl::Queue queue = api.clCreateCommandQueue(context, device, 0, &err);
    tenqcl::ck(err, "queue");
    Run r{api, context, queue, device};

    const std::string source = tool::kernel_source(TENQ_OPENCL_KERNEL, e.seed);
    std::string options = "-cl-std=CL1.2";
    if (mode == "sub-groups") options = "-cl-std=CL3.0 -DTENQ_SUBGROUPS=1";
    if (mode == "emulated sub-groups") options = "-cl-std=CL1.2 -DTENQ_SUBGROUPS=1 -DTENQ_EMULATE_SUBGROUPS=1";
    started = tool::seconds();
    tenqcl::Program full = r.build(source, options + " -DTENQ_LIGHT=0"), light = r.build(source, options + " -DTENQ_LIGHT=1");
    std::printf("  kernels built in %.1f s\n", tool::seconds() - started);
    tenqcl::Kernel build = r.kernel(full, "tenq_build"), seed = r.kernel(full, "tenq_seed");
    tenqcl::Kernel search = r.kernel(full, "tenq_search"), finish = r.kernel(full, "tenq_final");
    tenqcl::Kernel light_search = r.kernel(light, "tenq_search");

    const uint64_t words = tenq_dataset_words(id);
    tenqcl::Mem cache = r.buffer(e.cache.size() * 4), data = r.buffer(words * 4);
    r.put(cache, e.cache.data(), e.cache.size() * 4);
    uint32_t cmask = e.cache_mask(), reads = e.p.node_reads, nodes = (uint32_t)(words / 32);
    uint64_t sa = e.sa(), sb = e.sb();
    started = tool::seconds();
    uint32_t first = 0;
    r.launch(build, ((size_t)nodes * 2 + 255) / 256 * 256, 256,
             {{sizeof cache, &cache}, {4, &cmask}, {8, &sa}, {8, &sb}, {4, &reads}, {4, &first}, {4, &nodes}, {sizeof data, &data}});
    tenqcl::ck(api.clFinish(queue), "dataset");
    std::printf("  dataset built on the GPU in %.1f s\n", tool::seconds() - started);
    unsigned bad = 0;
    if (!production) {
        bad += r.get<uint32_t>(data, words) != e.data;
        std::printf("  dataset %s the CPU's\n", bad ? "DIFFERS from" : "equals");
    } else {
        const auto all = r.get<uint32_t>(data, words);
        unsigned differ = 0;
        uint32_t node[32];
        for (uint32_t i = 0; i < 4096; i++) {
            const uint32_t at = (uint32_t)(((uint64_t)i * 0x9e3779b9u) % nodes);
            tenq_dataset_node_checked(id, e.cache.data(), e.cache.size(), e.seed, at, node);
            differ += std::memcmp(node, &all[(size_t)at * 32], 128) != 0;
        }
        std::printf("  4096 dataset nodes: %u differ from the CPU\n", differ);
        bad += differ;
    }

    uint8_t pre[TENQ_POW_PREIMAGE_BYTES];
    tool::fixture(pre);
    const auto job_words = tool::job(pre);
    const auto prefix_words = tool::prefix();
    const uint32_t room = std::max<uint32_t>(batch, std::max(checks, 16u));
    tenqcl::Mem job = r.buffer(42 * 8), prefix = r.buffer(50 * 8), target = r.buffer(32), status = r.buffer(4), found = r.buffer(4);
    tenqcl::Mem seeds = r.buffer((size_t)room * 64), records = r.buffer((size_t)room * RECORD * 4), values = r.buffer((size_t)room * 32);
    r.put(job, job_words.data(), 42 * 8);
    r.put(prefix, prefix_words.data(), 50 * 8);
    // The native tool stores the dataset in the first binding.
    uint32_t mask = e.item_mask(), rounds = e.p.rounds, profile = e.id, shift = 31;
    const auto attempts = [&](bool from_cache, uint64_t start, uint32_t count) {
        const uint32_t zero = 0;
        r.put(found, &zero, 4);
        r.put(status, &zero, 4);
        const size_t per_attempt = ((size_t)count + 127) / 128 * 128;
        r.launch(seed, per_attempt, 128, {{sizeof job, &job}, {8, &start}, {4, &count}, {sizeof seeds, &seeds}});
        if (from_cache)
            r.launch(light_search, ((size_t)count + 3) / 4 * 128, 128,
                     {{sizeof cache, &cache}, {4, &cmask}, {8, &sa}, {8, &sb}, {4, &reads}, {4, &mask}, {4, &rounds},
                      {sizeof seeds, &seeds}, {sizeof prefix, &prefix}, {sizeof records, &records}, {4, &count},
                      {sizeof status, &status}});
        else
            r.launch(search, ((size_t)count + 3) / 4 * 128, 128,
                     {{sizeof data, &data}, {sizeof data, &data}, {sizeof data, &data}, {sizeof data, &data}, {4, &shift},
                      {4, &mask}, {4, &rounds}, {sizeof seeds, &seeds}, {sizeof prefix, &prefix},
                      {sizeof records, &records}, {4, &count}, {sizeof status, &status}});
        r.launch(finish, per_attempt, 128,
                 {{sizeof records, &records}, {sizeof prefix, &prefix}, {4, &profile}, {4, &count}, {sizeof target, &target},
                  {sizeof values, &values}, {sizeof found, &found}});
        tenqcl::ck(api.clFinish(queue), "attempts");
        if (r.get<uint32_t>(status, 1)[0]) throw std::runtime_error("the device spreads the 32 lanes over several sub-groups");
    };
    std::vector<uint8_t> easy(32, 0xff), hard(32, 0);
    r.put(target, easy.data(), 32);
    attempts(false, 0, checks);
    const auto checked = r.get<uint32_t>(values, (size_t)checks * 8);
    unsigned differ = tool::compare(e, pre, 0, checked, checks);
    std::printf("  %u full values: %u differ from the CPU\n", checks, differ);
    tool::print_digest(name, checked, checks);
    bad += differ;
    attempts(true, 1u << 30, 16);
    differ = tool::compare(e, pre, 1u << 30, r.get<uint32_t>(values, 16 * 8), 16);
    std::printf("  16 light values: %u differ from the CPU\n", differ);
    bad += differ;

    r.put(target, hard.data(), 32);
    double best = 1e30;
    for (int rep = 0; rep < 3; rep++) {
        started = tool::seconds();
        attempts(false, (uint64_t)rep * batch, batch);
        best = std::min(best, tool::seconds() - started);
    }
    std::printf("  full hash: %.1f kH/s over %u attempts\n", batch / best / 1000.0, batch);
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
