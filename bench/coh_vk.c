/* coh_vk: producer/consumer coherence test through RADV (see coh_common.h for the pattern).
 * One command buffer holds `steps` dispatches that ping-pong between two buffers,
 * with one of three syncs between them:
 *   barrier = SHADER_READ|WRITE -> SHADER_READ|WRITE   (what llama.cpp emits; RADV adds the L2 flush on GFX8)
 *   light   = 0 -> UNIFORM_READ                        (nonconformant; no L2 flush; diagnostic only)
 *   none    = no barrier                               (must fail: race)
 * The last dispatch is always followed by a normal SHADER_WRITE -> HOST_READ barrier.
 *
 * --vram puts both buffers in CPU-visible VRAM instead of system RAM (GTT). Run 1 was in GTT,
 * so its times were bound by the x1 riser, not by the card.
 *
 * --replay: per-token cost instead (see coh_common.h). For k = 100..2000 dispatches per token:
 *   record each  = reset + record the command buffer every token, then submit (what llama.cpp does)
 *   prerecorded  = record once, resubmit the same command buffer every token
 * each with sync barrier and light. Timed per token: CPU prep (recording), submit+GPU (submit to fence).
 *
 * Usage: PB_PCI_BUS=07 ./coh_vk [--smoke] [--vram] [--reps R] [--steps N] [--spv file.spv]
 *        PB_PCI_BUS=07 ./coh_vk --replay [--tokens T] [--n N] [--vram]
 */
#include "coh_common.h"
#include "coh_spv.h"
#include <vulkan/vulkan.h>

#define VKC(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d: %s -> VkResult %d\n", __FILE__, __LINE__, #x, (int)r_); exit(1); } } while (0)

static VkInstance inst;
static VkPhysicalDevice pdev;
static VkDevice dev;
static VkBuffer bufs[2];
static VkDeviceMemory mems[2];
static uint32_t *maps[2];
static VkPipeline g_pipe;
static VkPipelineLayout playout;
static VkDescriptorSet dsets[2]; /* [0]: src A, dst B   [1]: src B, dst A */
static int want_vram;

typedef struct {
    const char *name;
    int fam;
    VkQueue q;
    VkCommandPool pool;
    VkCommandBuffer cb;
    VkFence fence;
} queue_t;

static uint32_t find_mem(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pdev, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        VkMemoryPropertyFlags f = mp.memoryTypes[i].propertyFlags;
        int local = !!(f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (!(bits & (1u << i)) || (f & want) != want || local != want_vram) continue;
        static int said;
        if (!said++)
            printf("# vk buffers: memory type %u, %s, heap %llu MB\n", i,
                   local ? "VRAM (CPU-visible)" : "GTT (system RAM, reached over the riser)",
                   (unsigned long long)(mp.memoryHeaps[mp.memoryTypes[i].heapIndex].size >> 20));
        return i;
    }
    fprintf(stderr, "no host-visible coherent %s memory type\n", want_vram ? "VRAM" : "GTT");
    exit(1);
}

static int has_dev_ext(VkPhysicalDevice pd, const char *name) {
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(pd, NULL, &n, NULL);
    VkExtensionProperties *e = calloc(n, sizeof *e);
    vkEnumerateDeviceExtensionProperties(pd, NULL, &n, e);
    int ok = 0;
    for (uint32_t i = 0; i < n; i++) if (!strcmp(e[i].extensionName, name)) ok = 1;
    free(e);
    return ok;
}

static void pick_device(int bus) {
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                             .pApplicationName = "neolite coh_vk", .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    VKC(vkCreateInstance(&ici, NULL, &inst));
    uint32_t n = 0;
    VKC(vkEnumeratePhysicalDevices(inst, &n, NULL));
    VkPhysicalDevice *pd = calloc(n, sizeof *pd);
    VKC(vkEnumeratePhysicalDevices(inst, &n, pd));
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties2 p2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
        VkPhysicalDevicePCIBusInfoPropertiesEXT pci = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT };
        int has_pci = has_dev_ext(pd[i], VK_EXT_PCI_BUS_INFO_EXTENSION_NAME);
        if (has_pci) p2.pNext = &pci;
        vkGetPhysicalDeviceProperties2(pd[i], &p2);
        if (p2.properties.vendorID == 0x1002 && has_pci && (int)pci.pciBus == bus) {
            pdev = pd[i];
            printf("# vk: %s, PCI bus %02x, maxComputeWorkGroupCount.x %u\n", p2.properties.deviceName, pci.pciBus,
                   p2.properties.limits.maxComputeWorkGroupCount[0]);
            if (p2.properties.limits.maxComputeWorkGroupCount[0] < MAX_N / 64) {
                fprintf(stderr, "maxComputeWorkGroupCount.x too small for %u workgroups\n", MAX_N / 64);
                exit(1);
            }
        }
    }
    free(pd);
    if (!pdev) { fprintf(stderr, "no AMD Vulkan device on PCI bus %02x\n", bus); exit(1); }
}

static void setup_queue(queue_t *q) {
    vkGetDeviceQueue(dev, q->fam, 0, &q->q);
    VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                    .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, .queueFamilyIndex = q->fam };
    VKC(vkCreateCommandPool(dev, &pci, NULL, &q->pool));
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                        .commandPool = q->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                        .commandBufferCount = 1 };
    VKC(vkAllocateCommandBuffers(dev, &cai, &q->cb));
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VKC(vkCreateFence(dev, &fci, NULL, &q->fence));
}

static void make_buffer(int i) {
    VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)MAX_N * 4,
                               .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT };
    VKC(vkCreateBuffer(dev, &bci, NULL, &bufs[i]));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(dev, bufs[i], &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
        .memoryTypeIndex = find_mem(mr.memoryTypeBits,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VKC(vkAllocateMemory(dev, &mai, NULL, &mems[i]));
    VKC(vkBindBufferMemory(dev, bufs[i], mems[i], 0));
    VKC(vkMapMemory(dev, mems[i], 0, (VkDeviceSize)MAX_N * 4, 0, (void **)&maps[i]));
}

static void setup_pipeline(const char *spv) {
    VkDescriptorSetLayoutBinding b[2] = {
        { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1,
          .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT },
        { .binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1,
          .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT } };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                            .bindingCount = 2, .pBindings = b };
    VkDescriptorSetLayout dsl;
    VKC(vkCreateDescriptorSetLayout(dev, &dli, NULL, &dsl));
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                       .setLayoutCount = 1, .pSetLayouts = &dsl };
    VKC(vkCreatePipelineLayout(dev, &pli, NULL, &playout));

    const uint32_t *code = coh_spv;
    size_t size = sizeof coh_spv;
    uint32_t *filebuf = NULL;
    FILE *f = spv ? fopen(spv, "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        filebuf = malloc(sz > 0 ? sz : 4);
        if (sz > 0 && fread(filebuf, 1, sz, f) == (size_t)sz) { code = filebuf; size = sz; }
        fclose(f);
    }
    printf("# vk shader: %s (%zu bytes)\n", code == coh_spv ? "embedded hand-written SPIR-V" : spv, size);
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                     .codeSize = size, .pCode = code };
    VkShaderModule sm;
    VKC(vkCreateShaderModule(dev, &smi, NULL, &sm));
    free(filebuf);
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" },
        .layout = playout };
    VKC(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, NULL, &g_pipe));

    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                       .maxSets = 2, .poolSizeCount = 1, .pPoolSizes = &ps };
    VkDescriptorPool dp;
    VKC(vkCreateDescriptorPool(dev, &dpi, NULL, &dp));
    VkDescriptorSetLayout two[2] = { dsl, dsl };
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                        .descriptorPool = dp, .descriptorSetCount = 2, .pSetLayouts = two };
    VKC(vkAllocateDescriptorSets(dev, &dai, dsets));
}

/* Bind the first n uints of each buffer, so s.length() == n in the shader. */
static void bind_size(uint32_t n) {
    VkDescriptorBufferInfo a = { bufs[0], 0, (VkDeviceSize)n * 4 }, b = { bufs[1], 0, (VkDeviceSize)n * 4 };
    VkWriteDescriptorSet w[4];
    for (int s = 0; s < 2; s++)
        for (int k = 0; k < 2; k++)
            w[s * 2 + k] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = dsets[s], .dstBinding = k, .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo = ((s ^ k) == 0) ? &a : &b }; /* set0: A,B   set1: B,A */
    vkUpdateDescriptorSets(dev, 4, w, 0, NULL);
}

/* mode: 0 none, 1 barrier, 2 light */
static void record(queue_t *q, uint32_t n, int steps, int mode, VkCommandBufferUsageFlags flags) {
    VKC(vkResetCommandPool(dev, q->pool, 0));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = flags };
    VKC(vkBeginCommandBuffer(q->cb, &bi));
    vkCmdBindPipeline(q->cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipe);
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    if (mode == 1) {
        mb.srcAccessMask = mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    } else {
        mb.srcAccessMask = 0;
        mb.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
    }
    for (int k = 0; k < steps; k++) {
        vkCmdBindDescriptorSets(q->cb, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &dsets[k & 1], 0, NULL);
        vkCmdDispatch(q->cb, n / 64, 1, 1);
        if (mode && k < steps - 1)
            vkCmdPipelineBarrier(q->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0, 1, &mb, 0, NULL, 0, NULL);
    }
    VkMemoryBarrier hb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                           .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(q->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                         0, 1, &hb, 0, NULL, 0, NULL);
    VKC(vkEndCommandBuffer(q->cb));
}

/* returns wall us; exits on fence timeout */
static double submit_wait(queue_t *q, uint32_t n) {
    VKC(vkResetFences(dev, 1, &q->fence));
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &q->cb };
    double t0 = now_us();
    VKC(vkQueueSubmit(q->q, 1, &si, q->fence));
    VkResult fr = vkWaitForFences(dev, 1, &q->fence, VK_TRUE, FENCE_TIMEOUT_NS);
    double t1 = now_us();
    if (fr != VK_SUCCESS) {
        fprintf(stderr, "\nFENCE %s on vk %s queue, n=%u. Check: sudo dmesg | tail -30\n",
                fr == VK_TIMEOUT ? "TIMEOUT (5 s)" : "ERROR/DEVICE LOST", q->name, n);
        _exit(2);
    }
    return t1 - t0;
}

static void run(queue_t *q, int mode, int reps, int steps) {
    static const char *const names[] = {"none", "barrier", "light"};
    double *wall = calloc(reps, sizeof(double));
    for (int s = 0; s < NSIZES; s++) {
        uint32_t n = SIZES[s];
        int bad_reps = 0;
        uint64_t bad_elems = 0;
        bind_size(n);
        for (int r = -1; r < reps; r++) { /* r = -1 is a warmup */
            alarm(WATCHDOG_S);
            coh_init(maps[0], maps[1], n);
            record(q, n, steps, mode, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
            double w = submit_wait(q, n);
            uint64_t bad = coh_check(maps[0], maps[1], n, steps);
            if (r >= 0) { wall[r] = w; bad_reps += bad != 0; bad_elems += bad; }
        }
        coh_row("vk", q->name, names[mode], "all", n, steps, median(wall, reps), bad_reps, reps, bad_elems, mode == 0);
    }
    free(wall);
}

/* mode: 1 barrier, 2 light.  prerec: 0 record every token, 1 record once and resubmit */
static void replay(queue_t *q, int mode, int prerec, uint32_t n, int k, int tokens) {
    double *prep = calloc(tokens, sizeof(double)), *sub = calloc(tokens, sizeof(double)),
           *tot = calloc(tokens, sizeof(double));
    int bad = 0;
    bind_size(n);
    if (prerec) record(q, n, k, mode, 0);
    for (int t = -1; t < tokens; t++) { /* t = -1 is a warmup */
        alarm(WATCHDOG_S);
        coh_init(maps[0], maps[1], n);
        double t0 = now_us();
        if (!prerec) record(q, n, k, mode, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
        double t1 = now_us();
        double w = submit_wait(q, n);
        uint64_t b = coh_check(maps[0], maps[1], n, k);
        if (t >= 0) { prep[t] = t1 - t0; sub[t] = w; tot[t] = t1 - t0 + w; bad += b != 0; }
    }
    replay_row("vk", mode == 1 ? "barrier" : "light", prerec ? "prerecorded" : "record each", n, k,
               median(prep, tokens), median(sub, tokens), median(tot, tokens), bad, tokens);
    free(prep); free(sub); free(tot);
}

int main(int argc, char **argv) {
    int smoke = 0, reps = 10, steps = 64, do_replay = 0, tokens = 50;
    uint32_t rn = REPLAY_N;
    const char *spv = "coh.spv";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--smoke")) smoke = 1;
        else if (!strcmp(argv[i], "--vram")) want_vram = 1;
        else if (!strcmp(argv[i], "--replay")) do_replay = 1;
        else if (!strcmp(argv[i], "--tokens") && i + 1 < argc) tokens = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--n") && i + 1 < argc) rn = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--reps") && i + 1 < argc) reps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--steps") && i + 1 < argc) steps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--spv") && i + 1 < argc) spv = argv[++i];
        else { fprintf(stderr, "usage: PB_PCI_BUS=07 %s [--smoke] [--vram] [--reps R] [--steps N] [--spv f.spv] [--replay [--tokens T] [--n N]]\n", argv[0]); return 1; }
    }
    if (tokens < 1) tokens = 1;
    if (rn < 64 || rn > MAX_N || rn % 64) { fprintf(stderr, "--n must be a multiple of 64, 64..%u\n", MAX_N); return 1; }
    if (reps < 1) reps = 1;
    if (steps < 1) steps = 1;
    if (steps > 4096) steps = 4096;
    watchdog_start();
    int bus = want_bus();
    pick_device(bus);

    uint32_t nf = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(pdev, &nf, NULL);
    VkQueueFamilyProperties *qf = calloc(nf, sizeof *qf);
    vkGetPhysicalDeviceQueueFamilyProperties(pdev, &nf, qf);
    queue_t qs[2] = { { .name = "compute", .fam = -1 }, { .name = "graphics", .fam = -1 } };
    for (uint32_t i = 0; i < nf; i++) {
        int g = qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT, c = qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT;
        if (c && !g && qs[0].fam < 0) qs[0].fam = i;
        if (g && qs[1].fam < 0) qs[1].fam = i;
    }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci[2];
    uint32_t nq = 0;
    for (int i = 0; i < 2; i++)
        if (qs[i].fam >= 0)
            qci[nq++] = (VkDeviceQueueCreateInfo){ .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                                   .queueFamilyIndex = qs[i].fam, .queueCount = 1,
                                                   .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                               .queueCreateInfoCount = nq, .pQueueCreateInfos = qci };
    VKC(vkCreateDevice(pdev, &dci, NULL, &dev));
    make_buffer(0);
    make_buffer(1);
    setup_pipeline(spv);

    if (do_replay) {
        int ci = qs[0].fam >= 0 ? 0 : 1; /* llama.cpp submits on the compute queue when there is one */
        setup_queue(&qs[ci]);
        printf("# replay on vk %s queue: %d tokens (+1 warmup) per row, median per token, fence timeout 5 s\n",
               qs[ci].name, tokens);
        replay_header();
        for (int j = 0; j < NREPLAY_K; j++)
            for (int mode = 1; mode <= 2; mode++)
                for (int pre = 0; pre <= 1; pre++) replay(&qs[ci], mode, pre, rn, REPLAY_K[j], tokens);
        vkDeviceWaitIdle(dev);
        vkDestroyDevice(dev, NULL);
        vkDestroyInstance(inst, NULL);
        return 0;
    }
    if (!smoke) {
        printf("# reps %d (+1 warmup), %d steps per submit, fence timeout 5 s\n", reps, steps);
        coh_header();
    }
    for (int i = 0; i < 2; i++) {
        if (qs[i].fam < 0) { printf("# vk %s: no such queue family\n", qs[i].name); continue; }
        setup_queue(&qs[i]);
        if (smoke) {
            /* 4096 uints, 2 steps, normal barrier: proves the shader and the check before the real run */
            uint32_t n = 4096;
            bind_size(n);
            coh_init(maps[0], maps[1], n);
            record(&qs[i], n, 2, 1, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
            submit_wait(&qs[i], n);
            uint64_t bad = coh_check(maps[0], maps[1], n, 2);
            printf("SMOKE coh vk %s: A[0]=%u A[%u]=%u (want 2 %u), %llu wrong -> %s\n", qs[i].name, maps[0][0],
                   n - 1, maps[0][n - 1], n + 1, (unsigned long long)bad, bad ? "FAIL" : "PASS");
            continue;
        }
        run(&qs[i], 1, reps, steps);
        run(&qs[i], 2, reps, steps);
        run(&qs[i], 0, reps, steps);
    }
    vkDeviceWaitIdle(dev);
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(inst, NULL);
    return 0;
}
