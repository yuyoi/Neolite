/* vk_bench: N tiny compute dispatches in one command buffer, llama.cpp style
 * (descriptor set re-bound per dispatch, compute->compute memory barrier between
 * dispatches), on the RADV compute queue and on the graphics queue.
 *
 * Per rep: re-record (timed = "rec"), vkQueueSubmit (timed = "submit"),
 * fence wait (wall = submit start .. fence signalled), GPU timestamps around
 * the whole thing ("gpu"). Median over reps.
 *
 * Usage: PB_PCI_BUS=07 ./vk_bench [--smoke] [--reps R] [--spv file.spv]
 */
#include "common.h"
#include "bump_spv.h"
#include <vulkan/vulkan.h>

#define VKC(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d: %s -> VkResult %d\n", __FILE__, __LINE__, #x, (int)r_); exit(1); } } while (0)

static VkInstance inst;
static VkPhysicalDevice pdev;
static VkDevice dev;
static VkBuffer buf;
static VkDeviceMemory mem;
static uint32_t *map;
static VkPipeline g_pipe;
static VkPipelineLayout playout;
static VkDescriptorSet dset;
static float ts_period;

typedef struct {
    const char *name;
    int fam;
    VkQueue q;
    VkCommandPool pool;
    VkCommandBuffer cb;
    VkFence fence;
    VkQueryPool qp;
    uint64_t ts_mask; /* 0 = no timestamps */
} queue_t;

static uint32_t find_mem(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pdev, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    fprintf(stderr, "no host-visible coherent memory type\n");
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
                             .pApplicationName = "neolite vk_bench", .apiVersion = VK_API_VERSION_1_1 };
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
        fprintf(stderr, "vk device %u: %s vendor %04x bus %s%02x\n", i, p2.properties.deviceName,
                p2.properties.vendorID, has_pci ? "" : "?", has_pci ? pci.pciBus : 0);
        if (p2.properties.vendorID == 0x1002 && has_pci && (int)pci.pciBus == bus) {
            pdev = pd[i];
            ts_period = p2.properties.limits.timestampPeriod;
            printf("# vk: %s, PCI bus %02x, timestampPeriod %.2f ns\n",
                   p2.properties.deviceName, pci.pciBus, ts_period);
        }
    }
    free(pd);
    if (!pdev) { fprintf(stderr, "no AMD Vulkan device on PCI bus %02x\n", bus); exit(1); }
}

static void setup_queue(queue_t *q, uint32_t ts_bits) {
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
    q->ts_mask = ts_bits >= 64 ? ~0ull : ts_bits ? ((1ull << ts_bits) - 1) : 0;
    if (q->ts_mask) {
        VkQueryPoolCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                      .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2 };
        VKC(vkCreateQueryPool(dev, &qci, NULL, &q->qp));
    }
}

static VkShaderModule load_shader(const char *path) {
    const uint32_t *code = bump_spv;
    size_t size = sizeof bump_spv;
    uint32_t *filebuf = NULL;
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        filebuf = malloc(sz);
        if (sz > 0 && fread(filebuf, 1, sz, f) == (size_t)sz) { code = filebuf; size = sz; }
        fclose(f);
    }
    printf("# vk shader: %s (%zu bytes)\n", code == bump_spv ? "embedded hand-written SPIR-V" : path, size);
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                     .codeSize = size, .pCode = code };
    VkShaderModule sm;
    VKC(vkCreateShaderModule(dev, &smi, NULL, &sm));
    free(filebuf);
    return sm;
}

static void setup_pipeline(const char *spv) {
    VkDescriptorSetLayoutBinding b = { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                       .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                            .bindingCount = 1, .pBindings = &b };
    VkDescriptorSetLayout dsl;
    VKC(vkCreateDescriptorSetLayout(dev, &dli, NULL, &dsl));
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                       .setLayoutCount = 1, .pSetLayouts = &dsl };
    VKC(vkCreatePipelineLayout(dev, &pli, NULL, &playout));
    VkShaderModule sm = load_shader(spv);
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" },
        .layout = playout };
    VKC(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, NULL, &g_pipe));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                       .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &ps };
    VkDescriptorPool dp;
    VKC(vkCreateDescriptorPool(dev, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    VKC(vkAllocateDescriptorSets(dev, &dai, &dset));
    VkDescriptorBufferInfo dbi = { buf, 0, NBUF * 4 };
    VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = dset,
                               .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                               .pBufferInfo = &dbi };
    vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
}

static void record(queue_t *q, int n, int barrier) {
    VKC(vkResetCommandPool(dev, q->pool, 0));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                    .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    VKC(vkBeginCommandBuffer(q->cb, &bi));
    if (q->ts_mask) {
        vkCmdResetQueryPool(q->cb, q->qp, 0, 2);
        vkCmdWriteTimestamp(q->cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, q->qp, 0);
    }
    vkCmdBindPipeline(q->cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipe);
    /* Barrier variants (what RADV 25.0.7 emits on GFX8, from radv_src/dst_access_flush):
     *  1 barrier: SHADER_WRITE -> SHADER_READ|WRITE. CS_PARTIAL_FLUSH + L1 + K$ + L2 writeback/invalidate.
     *  2 llama:   MEMORY_READ|WRITE both sides, stages COMPUTE|TRANSFER: what ggml-vulkan's
     *             ggml_vk_sync_buffers uses (from memory, check against your tree). Adds CB/DB flushes.
     *  3 light:   access 0 -> UNIFORM_READ. CS_PARTIAL_FLUSH + L1 + K$ only, NO L2 flush = raw "full".
     *             Not what the spec says for a storage write, but it is the flush we want. */
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    VkPipelineStageFlags st = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    if (barrier == 1) {
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    } else if (barrier == 2) {
        mb.srcAccessMask = mb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        st |= VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (barrier == 3) {
        mb.srcAccessMask = 0;
        mb.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
    }
    for (int i = 0; i < n; i++) {
        /* llama.cpp binds new descriptors for every op; do the same so RADV re-emits user SGPRs. */
        vkCmdBindDescriptorSets(q->cb, VK_PIPELINE_BIND_POINT_COMPUTE, playout, 0, 1, &dset, 0, NULL);
        vkCmdDispatch(q->cb, 1, 1, 1);
        if (barrier && i < n - 1)
            vkCmdPipelineBarrier(q->cb, st, st, 0, 1, &mb, 0, NULL, 0, NULL);
    }
    VkMemoryBarrier hb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                           .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(q->cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                         0, 1, &hb, 0, NULL, 0, NULL);
    if (q->ts_mask) vkCmdWriteTimestamp(q->cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, q->qp, 1);
    VKC(vkEndCommandBuffer(q->cb));
}

static void run(queue_t *q, int barrier, int reps, int warm) {
    static const char *const names[] = {"none", "barrier", "llama", "light"};
    const char *sync = names[barrier];
    double wall_med[NNS], gpu_med[NNS];
    double *rec = calloc(reps, sizeof(double)), *sub = calloc(reps, sizeof(double));
    double *wall = calloc(reps, sizeof(double)), *gpu = calloc(reps, sizeof(double));
    for (int k = 0; k < NNS; k++) {
        int n = NS[k], bad = 0;
        for (int r = -warm; r < reps; r++) {
            alarm(WATCHDOG_S);
            memset(map, 0, NBUF * 4);
            double t0 = now_us();
            record(q, n, barrier);
            double t1 = now_us();
            VKC(vkResetFences(dev, 1, &q->fence));
            VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1,
                                .pCommandBuffers = &q->cb };
            VKC(vkQueueSubmit(q->q, 1, &si, q->fence));
            double t2 = now_us();
            VkResult fr = vkWaitForFences(dev, 1, &q->fence, VK_TRUE, FENCE_TIMEOUT_NS);
            double t3 = now_us();
            if (fr != VK_SUCCESS) {
                fprintf(stderr, "\nFENCE %s on vk %s queue, N=%d. Check: sudo dmesg | tail -30\n",
                        fr == VK_TIMEOUT ? "TIMEOUT (2 s)" : "ERROR/DEVICE LOST", q->name, n);
                _exit(2); /* no cleanup: vkDestroy* could block on a hung queue */
            }
            uint64_t ts[2] = {0, 0};
            double g = -1;
            if (q->ts_mask &&
                vkGetQueryPoolResults(dev, q->qp, 0, 2, sizeof ts, ts, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
                g = (double)((ts[1] - ts[0]) & q->ts_mask) * ts_period / 1000.0;
            for (int i = 0; i < NBUF; i++) if (map[i] != (uint32_t)n) { bad += r >= 0; break; }
            if (r >= 0) { rec[r] = t1 - t0; sub[r] = t2 - t1; wall[r] = t3 - t1; gpu[r] = g; }
        }
        wall_med[k] = median(wall, reps);
        gpu_med[k] = gpu[0] >= 0 ? median(gpu, reps) : -1;
        print_row("vk", q->name, sync, n, median(rec, reps), median(sub, reps), wall_med[k], gpu_med[k], bad, reps);
    }
    print_marginal("vk", q->name, sync, wall_med, gpu_med);
    free(rec); free(sub); free(wall); free(gpu);
}

int main(int argc, char **argv) {
    int smoke = 0, reps = 30;
    const char *spv = "bump.spv";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--smoke")) smoke = 1;
        else if (!strcmp(argv[i], "--reps") && i + 1 < argc) reps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--spv") && i + 1 < argc) spv = argv[++i];
        else { fprintf(stderr, "usage: PB_PCI_BUS=07 %s [--smoke] [--reps R] [--spv f.spv]\n", argv[0]); return 1; }
    }
    if (reps < 1) reps = 1;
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

    VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = NBUF * 4,
                               .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT };
    VKC(vkCreateBuffer(dev, &bci, NULL, &buf));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(dev, buf, &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
        .memoryTypeIndex = find_mem(mr.memoryTypeBits,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VKC(vkAllocateMemory(dev, &mai, NULL, &mem));
    VKC(vkBindBufferMemory(dev, buf, mem, 0));
    VKC(vkMapMemory(dev, mem, 0, NBUF * 4, 0, (void **)&map));
    setup_pipeline(spv);

    printf("# reps %d (median), warmup 3, fence timeout 2 s, buffer %d uints, 1 workgroup x 64 threads per dispatch\n",
           smoke ? 1 : reps, NBUF);
    print_header();
    for (int i = 0; i < 2; i++) {
        if (qs[i].fam < 0) { printf("| vk | %s | - | - | - | - | - | - | no such queue family |\n", qs[i].name); continue; }
        setup_queue(&qs[i], qf[qs[i].fam].timestampValidBits);
        if (smoke) {
            /* one dispatch, one submit: proves the path works before the big loop */
            memset(map, 0, NBUF * 4);
            record(&qs[i], 1, 1);
            VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1,
                                .pCommandBuffers = &qs[i].cb };
            VKC(vkQueueSubmit(qs[i].q, 1, &si, qs[i].fence));
            if (vkWaitForFences(dev, 1, &qs[i].fence, VK_TRUE, FENCE_TIMEOUT_NS) != VK_SUCCESS) {
                fprintf(stderr, "SMOKE: fence timeout on vk %s\n", qs[i].name);
                _exit(2);
            }
            printf("SMOKE vk %s: d[0]=%u d[63]=%u (want 1 1) %s\n", qs[i].name, map[0], map[63],
                   map[0] == 1 && map[63] == 1 ? "PASS" : "FAIL");
            continue;
        }
        run(&qs[i], 1, reps, 3);
        run(&qs[i], 2, reps, 3);
        run(&qs[i], 3, reps, 3);
        run(&qs[i], 0, reps, 3);
    }
    vkDeviceWaitIdle(dev);
    vkDestroyDevice(dev, NULL); /* rest is freed with the device/process */
    vkDestroyInstance(inst, NULL);
    return 0;
}
