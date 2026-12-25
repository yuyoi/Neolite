// vk_isa: compile a compute SPIR-V with RADV and dump its gfx803 ISA + stats via
// VK_KHR_pipeline_executable_properties. No dispatch: compile only (touches the device for create only).
// Usage: PB_PCI_BUS=07 ./vk_isa shader.spv nbind pushbytes spec0 spec1 spec2 spec3 [define-free]
// Output: stats lines, then each internal representation (NIR / ACO IR / Assembly) as text.
#define _GNU_SOURCE
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s = %d\n", #x, r_); exit(1); } } while (0)

static int pick_bus(VkInstance inst, VkPhysicalDevice *out) {
    const char *b = getenv("PB_PCI_BUS");
    if (!b) { fprintf(stderr, "PB_PCI_BUS required\n"); exit(1); }
    unsigned want = strtoul(b, 0, 16);
    uint32_t n = 16; VkPhysicalDevice pd[16];
    CK(vkEnumeratePhysicalDevices(inst, &n, pd));
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDevicePCIBusInfoPropertiesEXT pci = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT };
        VkPhysicalDeviceProperties2 p2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &pci };
        vkGetPhysicalDeviceProperties2(pd[i], &p2);
        if (pci.pciBus == want) { *out = pd[i]; return 0; }
    }
    fprintf(stderr, "no Vulkan device on bus %02x\n", want); exit(1);
}

int main(int argc, char **argv) {
    if (argc < 8) { fprintf(stderr, "usage: vk_isa shader.spv nbind pushbytes s0 s1 s2 s3\n"); return 1; }
    FILE *f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint32_t *code = malloc(sz); if (fread(code, 1, sz, f) != (size_t)sz) return 1; fclose(f);
    int nbind = atoi(argv[2]), pushb = atoi(argv[3]);
    uint32_t spec[4]; for (int i = 0; i < 4; i++) spec[i] = strtoul(argv[4 + i], 0, 0);

    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    VkInstance inst; CK(vkCreateInstance(&ici, 0, &inst));
    VkPhysicalDevice pd; pick_bus(inst, &pd);
    float prio = 1; uint32_t qf = 0;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR pef = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR, .pipelineExecutableInfo = VK_TRUE };
    VkPhysicalDeviceVulkan11Features f11 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &pef, .storageBuffer16BitAccess = VK_TRUE };
    const char *ext[] = { "VK_KHR_pipeline_executable_properties" };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f11, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci, .enabledExtensionCount = 1, .ppEnabledExtensionNames = ext };
    VkDevice dev; CK(vkCreateDevice(pd, &dci, 0, &dev));

    VkDescriptorSetLayoutBinding bd[8];
    for (int i = 0; i < nbind; i++) bd[i] = (VkDescriptorSetLayoutBinding){ .binding = i, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT };
    VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = nbind, .pBindings = bd };
    VkDescriptorSetLayout dsl; CK(vkCreateDescriptorSetLayout(dev, &dl, 0, &dsl));
    VkPushConstantRange pr = { .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = pushb };
    VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr };
    VkPipelineLayout lay; CK(vkCreatePipelineLayout(dev, &pl, 0, &lay));
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sz, .pCode = code };
    VkShaderModule sm; CK(vkCreateShaderModule(dev, &smi, 0, &sm));
    VkSpecializationMapEntry me[4]; for (int i = 0; i < 4; i++) me[i] = (VkSpecializationMapEntry){ i, i * 4, 4 };
    VkSpecializationInfo si = { 4, me, 16, spec };
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .flags = VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR | VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main", .pSpecializationInfo = &si },
        .layout = lay };
    VkPipeline pipe; CK(vkCreateComputePipelines(dev, 0, 1, &cpi, 0, &pipe));

    PFN_vkGetPipelineExecutableStatisticsKHR gst = (void *)vkGetDeviceProcAddr(dev, "vkGetPipelineExecutableStatisticsKHR");
    PFN_vkGetPipelineExecutableInternalRepresentationsKHR gir = (void *)vkGetDeviceProcAddr(dev, "vkGetPipelineExecutableInternalRepresentationsKHR");
    VkPipelineExecutableInfoKHR ei = { .sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR, .pipeline = pipe, .executableIndex = 0 };
    uint32_t ns = 0; CK(gst(dev, &ei, &ns, 0));
    VkPipelineExecutableStatisticKHR *st = calloc(ns, sizeof *st);
    for (uint32_t i = 0; i < ns; i++) st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR;
    CK(gst(dev, &ei, &ns, st));
    for (uint32_t i = 0; i < ns; i++) {
        printf("STAT %s = ", st[i].name);
        switch (st[i].format) {
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR: printf("%llu\n", (unsigned long long)st[i].value.u64); break;
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR: printf("%lld\n", (long long)st[i].value.i64); break;
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR: printf("%f\n", st[i].value.f64); break;
        default: printf("%d\n", (int)st[i].value.b32);
        }
    }
    uint32_t nr = 0; CK(gir(dev, &ei, &nr, 0));
    VkPipelineExecutableInternalRepresentationKHR *ir = calloc(nr, sizeof *ir);
    for (uint32_t i = 0; i < nr; i++) ir[i].sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR;
    CK(gir(dev, &ei, &nr, ir));
    for (uint32_t i = 0; i < nr; i++) { ir[i].pData = calloc(1, ir[i].dataSize + 1); }
    CK(gir(dev, &ei, &nr, ir));
    for (uint32_t i = 0; i < nr; i++) printf("\n===== IR %s (%s)\n%s\n", ir[i].name, ir[i].description, (char *)ir[i].pData);
    return 0;
}
