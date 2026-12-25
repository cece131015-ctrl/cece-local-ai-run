// nucleo/src/kernels/vulkan/cocinero.cpp
#include "cocinero.hpp"

#define VK_NO_PROTOTYPES
#include "../../../terceros/vulkan/vulkan_core.h"
#include "spirv.h"
#include "spirv_silu.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace cece::nucleo {

namespace {

// ---------------------------------------------------------------- carga de Vulkan en tiempo de ejecución
#define CECE_VK_GLOBALES(X) X(vkCreateInstance) X(vkEnumerateInstanceVersion)
#define CECE_VK_INSTANCIA(X)                                                                                      \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties)                           \
    X(vkGetPhysicalDeviceProperties2) X(vkGetPhysicalDeviceMemoryProperties)                                      \
    X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)                          \
    X(vkEnumerateDeviceExtensionProperties)
#define CECE_VK_DISPOSITIVO(X)                                                                                    \
    X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements)  \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkUnmapMemory)                     \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateDescriptorSetLayout)                               \
    X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout)                          \
    X(vkCreateComputePipelines) X(vkDestroyPipeline) X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool)          \
    X(vkResetDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreateCommandPool)         \
    X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer)             \
    X(vkResetCommandBuffer) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants)                 \
    X(vkCmdDispatch) X(vkCmdCopyBuffer) X(vkCmdPipelineBarrier) X(vkQueueSubmit) X(vkCreateFence)                 \
    X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkDeviceWaitIdle)

struct Vk {
#define DECL(f) PFN_##f f = nullptr;
    PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
    CECE_VK_GLOBALES(DECL) CECE_VK_INSTANCIA(DECL) CECE_VK_DISPOSITIVO(DECL)
#undef DECL
    void * lib = nullptr;

    bool cargar(std::string & err) {
        if (vkGetInstanceProcAddr) return true;
#if defined(_WIN32)
        HMODULE h = LoadLibraryA("vulkan-1.dll");
        if (!h) { err = "vulkan-1.dll isn't there (the GPU driver with Vulkan is missing)"; return false; }
        lib = h;
        vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr) (void *) GetProcAddress(h, "vkGetInstanceProcAddr");
#else
        const char * nombres[] = {"libvulkan.so.1", "libvulkan.so", "libvulkan.dylib", "libvulkan.1.dylib", "libMoltenVK.dylib"};
        for (const char * n : nombres) if ((lib = dlopen(n, RTLD_NOW | RTLD_LOCAL))) break;
        if (!lib) { err = "libvulkan isn't there (the GPU driver with Vulkan is missing)"; return false; }
        vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr) dlsym(lib, "vkGetInstanceProcAddr");
#endif
        if (!vkGetInstanceProcAddr) { err = "incomplete Vulkan"; return false; }
#define CARGA(f) f = (PFN_##f) vkGetInstanceProcAddr(nullptr, #f);
        CECE_VK_GLOBALES(CARGA)
#undef CARGA
        return vkCreateInstance != nullptr;
    }
    void instancia(VkInstance i) {
#define CARGA(f) f = (PFN_##f) vkGetInstanceProcAddr(i, #f);
        CECE_VK_INSTANCIA(CARGA)
#undef CARGA
    }
    void dispositivo(VkDevice d) {
#define CARGA(f) f = (PFN_##f) vkGetDeviceProcAddr(d, #f);
        CECE_VK_DISPOSITIVO(CARGA)
#undef CARGA
    }
};

Vk & vk() {
    static Vk v;
    return v;
}

VkInstance crear_instancia(std::string & err) {
    Vk & v = vk();
    if (!v.cargar(err)) return VK_NULL_HANDLE;
    VkApplicationInfo app {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "cece-local-ai-run";
    app.apiVersion = VK_API_VERSION_1_1;
    uint32_t ver = VK_API_VERSION_1_0;
    if (v.vkEnumerateInstanceVersion) v.vkEnumerateInstanceVersion(&ver);
    if (ver < VK_API_VERSION_1_1) app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo ci {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
#if defined(__APPLE__)
    const char * ext[] = {"VK_KHR_portability_enumeration"};
    ci.enabledExtensionCount = 1;
    ci.ppEnabledExtensionNames = ext;
    ci.flags = 0x00000001;  // VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
#endif
    VkInstance inst = VK_NULL_HANDLE;
    if (v.vkCreateInstance(&ci, nullptr, &inst) != VK_SUCCESS) {
        err = "couldn't start Vulkan (old driver?)";
        return VK_NULL_HANDLE;
    }
    v.instancia(inst);
    return inst;
}

const char * nombre_fabricante(uint32_t id) {
    switch (id) {
        case 0x10DE: return "NVIDIA";
        case 0x1002: case 0x1022: return "AMD";
        case 0x8086: return "Intel";
        case 0x106B: return "Apple";
        case 0x13B5: return "ARM";
        case 0x5143: return "Qualcomm";
        case 0x10005: return "Mesa";
        default: return "?";
    }
}

InfoGpu describir(VkPhysicalDevice pd, int i) {
    Vk & v = vk();
    InfoGpu g;
    g.indice = i;
    VkPhysicalDeviceProperties pr {};
    v.vkGetPhysicalDeviceProperties(pd, &pr);
    g.nombre = pr.deviceName;
    g.id_fabricante = pr.vendorID;
    g.id_dispositivo = pr.deviceID;
    g.fabricante = nombre_fabricante(pr.vendorID);
    g.version_driver = pr.driverVersion;
    g.version_api = pr.apiVersion;
    g.max_bufer = pr.limits.maxStorageBufferRange;
    g.discreta = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    g.integrada = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    g.software = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
    if (v.vkGetPhysicalDeviceProperties2 && pr.apiVersion >= VK_API_VERSION_1_2) {
        VkPhysicalDeviceDriverProperties dp {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 p2 {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &dp;
        v.vkGetPhysicalDeviceProperties2(pd, &p2);
        g.driver = dp.driverName;
        g.info_driver = dp.driverInfo;
    }
    if (v.vkGetPhysicalDeviceProperties2 && pr.apiVersion >= VK_API_VERSION_1_1) {
        uint32_t n = 0;
        bool con_pci = false;
        if (v.vkEnumerateDeviceExtensionProperties && v.vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, nullptr) == VK_SUCCESS && n > 0) {
            std::vector<VkExtensionProperties> ext(n);
            if (v.vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, ext.data()) >= 0)
                for (const auto & x : ext) con_pci |= std::strcmp(x.extensionName, VK_EXT_PCI_BUS_INFO_EXTENSION_NAME) == 0;
        }
        VkPhysicalDeviceIDProperties id {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDevicePCIBusInfoPropertiesEXT bus {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 p2 {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &id;
        if (con_pci) id.pNext = &bus;
        v.vkGetPhysicalDeviceProperties2(pd, &p2);
        char t[8];
        for (int k = 0; k < (int) VK_UUID_SIZE; ++k) {
            std::snprintf(t, sizeof t, k == 4 || k == 6 || k == 8 || k == 10 ? "-%02x" : "%02x", id.deviceUUID[k]);
            g.uuid += t;
        }
        if (con_pci) {
            char b[32];
            std::snprintf(b, sizeof b, "%04x:%02x:%02x.%x", bus.pciDomain, bus.pciBus, bus.pciDevice, bus.pciFunction);
            g.pci = b;
        }
    }
    VkPhysicalDeviceMemoryProperties mp {};
    v.vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t h = 0; h < mp.memoryHeapCount; ++h)
        if (mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) g.vram = std::max<uint64_t>(g.vram, mp.memoryHeaps[h].size);
    return g;
}

}  // namespace

std::vector<InfoGpu> listar_gpus_vulkan(std::string * error) {
    std::string err;
    std::vector<InfoGpu> r;
    VkInstance inst = crear_instancia(err);
    if (!inst) {
        if (error) *error = err;
        return r;
    }
    Vk & v = vk();
    uint32_t n = 0;
    v.vkEnumeratePhysicalDevices(inst, &n, nullptr);
    std::vector<VkPhysicalDevice> pds(n);
    if (n) v.vkEnumeratePhysicalDevices(inst, &n, pds.data());
    for (uint32_t i = 0; i < n; ++i) r.push_back(describir(pds[i], (int) i));
    v.vkDestroyInstance(inst, nullptr);
    if (r.empty() && error) *error = "Vulkan doesn't see any GPU";
    return r;
}

// ---------------------------------------------------------------- cocinero
struct BuferGpu {
    Cocinero * dueno = nullptr;  // la gráfica donde está (puede haber varias)
    VkBuffer b = VK_NULL_HANDLE;
    VkDeviceMemory m = VK_NULL_HANDLE;
    uint64_t bytes = 0;
    void * mapa = nullptr;  // solo los visibles desde la CPU
};

struct Cocinero::Impl {
    VkInstance inst = VK_NULL_HANDLE;
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    VkDevice dev = VK_NULL_HANDLE;
    VkQueue cola = VK_NULL_HANDLE;
    uint32_t familia = 0;
    VkPhysicalDeviceMemoryProperties mem {};
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPipelineLayout pl = VK_NULL_HANDLE;
    std::map<int, VkPipeline> tuberias;  // por formato
    std::map<int, VkPipeline> tuberias_gemm;  // por formato: matmul por bloques para muchos tokens (leer el prompt)
    VkPipeline tub_silu = VK_NULL_HANDLE;     // activación de los expertos (silu.comp)
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkCommandPool cpool = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkFence valla = VK_NULL_HANDLE;
    BuferGpu intercambio;  // entradas y salidas (visible desde la CPU)
    BuferGpu escala;       // búfer intermedio para subir pesos
    // 🔮 Subidas por adelantado (sin esperar): su propio búfer intermedio, comandos y valla.
    BuferGpu escala2;
    VkCommandBuffer cb2 = VK_NULL_HANDLE;
    VkFence valla2 = VK_NULL_HANDLE;
    bool adelanto_en_curso = false;  // hay una subida por adelantado enviada (su búfer no se puede tocar hasta la valla)
    bool barrera_adelanto = false;   // el siguiente envío tiene que esperar a esas copias
    std::mutex mu;
    uint32_t max_sets = 1024;

    int tipo_memoria(uint32_t bits, VkMemoryPropertyFlags quiero, VkMemoryPropertyFlags evitar = 0) const {
        for (uint32_t i = 0; i < mem.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (mem.memoryTypes[i].propertyFlags & quiero) == quiero &&
                (mem.memoryTypes[i].propertyFlags & evitar) == 0)
                return (int) i;
        return -1;
    }
    bool crear_bufer(BuferGpu & b, uint64_t bytes, bool visible) {
        Vk & v = vk();
        VkBufferCreateInfo bi {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = std::max<uint64_t>(bytes, 16);
        bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        if (v.vkCreateBuffer(dev, &bi, nullptr, &b.b) != VK_SUCCESS) return false;
        VkMemoryRequirements req;
        v.vkGetBufferMemoryRequirements(dev, b.b, &req);
        int t = visible ? tipo_memoria(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                                                VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
                        : tipo_memoria(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (visible && t < 0)
            t = tipo_memoria(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (t < 0) {
            v.vkDestroyBuffer(dev, b.b, nullptr);
            b.b = VK_NULL_HANDLE;
            return false;
        }
        VkMemoryAllocateInfo ai {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = (uint32_t) t;
        if (v.vkAllocateMemory(dev, &ai, nullptr, &b.m) != VK_SUCCESS) {
            v.vkDestroyBuffer(dev, b.b, nullptr);
            b.b = VK_NULL_HANDLE;
            return false;
        }
        v.vkBindBufferMemory(dev, b.b, b.m, 0);
        b.bytes = bytes;
        if (visible) v.vkMapMemory(dev, b.m, 0, VK_WHOLE_SIZE, 0, &b.mapa);
        return true;
    }
    void destruir_bufer(BuferGpu & b) {
        Vk & v = vk();
        if (b.mapa) v.vkUnmapMemory(dev, b.m);
        if (b.b) v.vkDestroyBuffer(dev, b.b, nullptr);
        if (b.m) v.vkFreeMemory(dev, b.m, nullptr);
        b = BuferGpu {};
    }
    void empezar() {
        Vk & v = vk();
        v.vkResetCommandBuffer(cb, 0);
        VkCommandBufferBeginInfo bi {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        v.vkBeginCommandBuffer(cb, &bi);
    }
    void enviar_y_esperar() {
        Vk & v = vk();
        v.vkEndCommandBuffer(cb);
        VkSubmitInfo si {VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        v.vkResetFences(dev, 1, &valla);
        if (v.vkQueueSubmit(cola, 1, &si, valla) != VK_SUCCESS) throw std::runtime_error("the GPU rejected the job");
        if (v.vkWaitForFences(dev, 1, &valla, VK_TRUE, 60ull * 1000000000ull) != VK_SUCCESS)
            throw std::runtime_error("the GPU didn't answer (driver hung?)");
    }
    // Un descriptor con los tres búferes (pesos, entrada y salida: estos dos, el de intercambio).
    VkDescriptorSet descriptor(VkBuffer pesos) {
        Vk & v = vk();
        VkDescriptorSet ds;
        VkDescriptorSetAllocateInfo ai {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &dsl;
        if (v.vkAllocateDescriptorSets(dev, &ai, &ds) != VK_SUCCESS) throw std::runtime_error("the GPU has no more descriptors");
        VkDescriptorBufferInfo bi[3] = {{pesos, 0, VK_WHOLE_SIZE}, {intercambio.b, 0, VK_WHOLE_SIZE}, {intercambio.b, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet wr[3] {};
        for (int k = 0; k < 3; ++k) {
            wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[k].dstSet = ds;
            wr[k].dstBinding = (uint32_t) k;
            wr[k].descriptorCount = 1;
            wr[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            wr[k].pBufferInfo = &bi[k];
        }
        v.vkUpdateDescriptorSets(dev, 3, wr, 0, nullptr);
        return ds;
    }
    // Un producto (pesos en la VRAM, entrada y salida en el búfer de intercambio) dentro del envío abierto.
    // `gemm`: muchos tokens, por bloques.  Devuelve si usó el de bloques.
    bool despachar(const Peso & w, uint64_t x_off, int64_t ld_x, uint64_t y_off, int64_t ld_y, int n_tok, int64_t r0,
                   int64_t filas, bool gemm_vale) {
        Vk & v = vk();
        VkDescriptorSet ds = descriptor(w.gpu->b);
        auto g = tuberias_gemm.find((int) w.tipo);
        const bool gemm = gemm_vale && g != tuberias_gemm.end();
        v.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, gemm ? g->second : tuberias.at((int) w.tipo));
        v.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, nullptr);
        uint32_t pcv[10] = {(uint32_t) w.ne[0], (uint32_t) (r0 + filas), (uint32_t) n_tok, (uint32_t) w.gpu_base,
                            (uint32_t) w.nb1, (uint32_t) x_off, (uint32_t) ld_x, (uint32_t) y_off, (uint32_t) ld_y, (uint32_t) r0};
        // Como mucho 65535 grupos por dimensión: las filas se envían por partes si hace falta.
        const int64_t por_grupo = gemm ? 32 : 1;  // filas por grupo
        const int64_t paso = 65535 * por_grupo;
        for (int64_t f0 = 0; f0 < filas; f0 += paso) {
            const int64_t nf = std::min<int64_t>(paso, filas - f0);
            pcv[9] = (uint32_t) (r0 + f0);
            v.vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pcv, pcv);
            if (gemm) v.vkCmdDispatch(cb, (uint32_t) ((nf + 31) / 32), (uint32_t) ((n_tok + 31) / 32), 1);
            else v.vkCmdDispatch(cb, (uint32_t) nf, (uint32_t) ((n_tok + 7) / 8), 1);
        }
        return gemm;
    }
    void barrera(VkAccessFlags de, VkAccessFlags a, VkPipelineStageFlags e1, VkPipelineStageFlags e2) {
        VkMemoryBarrier mb {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = de;
        mb.dstAccessMask = a;
        vk().vkCmdPipelineBarrier(cb, e1, e2, 0, 1, &mb, 0, nullptr, 0, nullptr);
    }
};

std::unique_ptr<Cocinero> Cocinero::crear(int indice, uint64_t limite_vram, std::string & err) {
    std::unique_ptr<Cocinero> c(new Cocinero());
    c->d_ = std::make_unique<Impl>();
    Impl & d = *c->d_;
    Vk & v = vk();
    d.inst = crear_instancia(err);
    if (!d.inst) return nullptr;
    uint32_t n = 0;
    v.vkEnumeratePhysicalDevices(d.inst, &n, nullptr);
    std::vector<VkPhysicalDevice> pds(n);
    if (n) v.vkEnumeratePhysicalDevices(d.inst, &n, pds.data());
    if (n == 0) {
        err = "Vulkan doesn't see any GPU";
        return nullptr;
    }
    int elegido = indice;
    if (elegido < 0 || elegido >= (int) n) {
        int mejor = -1, punt = -1;
        for (uint32_t i = 0; i < n; ++i) {
            const InfoGpu g = describir(pds[i], (int) i);
            const int p = g.discreta ? 3 : g.integrada ? 2 : g.software ? 0 : 1;
            if (p > punt || (p == punt && g.vram > describir(pds[mejor], mejor).vram)) {
                punt = p;
                mejor = (int) i;
            }
        }
        elegido = mejor;
    }
    d.pd = pds[elegido];
    c->info_ = describir(d.pd, elegido);
    v.vkGetPhysicalDeviceMemoryProperties(d.pd, &d.mem);
    // Cola de cálculo
    uint32_t nf = 0;
    v.vkGetPhysicalDeviceQueueFamilyProperties(d.pd, &nf, nullptr);
    std::vector<VkQueueFamilyProperties> fams(nf);
    v.vkGetPhysicalDeviceQueueFamilyProperties(d.pd, &nf, fams.data());
    d.familia = UINT32_MAX;
    for (uint32_t i = 0; i < nf; ++i)
        if (fams[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { d.familia = i; break; }
    if (d.familia == UINT32_MAX) {
        err = "the GPU has no compute queue";
        return nullptr;
    }
    const float prioridad = 1.0f;
    VkDeviceQueueCreateInfo qi {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = d.familia;
    qi.queueCount = 1;
    qi.pQueuePriorities = &prioridad;
    VkDeviceCreateInfo di {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
#if defined(__APPLE__)
    const char * dext[] = {"VK_KHR_portability_subset"};
    di.enabledExtensionCount = 1;
    di.ppEnabledExtensionNames = dext;
#endif
    if (v.vkCreateDevice(d.pd, &di, nullptr, &d.dev) != VK_SUCCESS) {
        err = "couldn't open the GPU with Vulkan";
        return nullptr;
    }
    v.dispositivo(d.dev);
    v.vkGetDeviceQueue(d.dev, d.familia, 0, &d.cola);
    // Tuberías: una por formato, mismo diseño (3 búferes + constantes).
    VkDescriptorSetLayoutBinding bs[3] {};
    for (int i = 0; i < 3; ++i) {
        bs[i].binding = (uint32_t) i;
        bs[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bs[i].descriptorCount = 1;
        bs[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dli {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dli.bindingCount = 3;
    dli.pBindings = bs;
    v.vkCreateDescriptorSetLayout(d.dev, &dli, nullptr, &d.dsl);
    VkPushConstantRange pc {VK_SHADER_STAGE_COMPUTE_BIT, 0, 10 * sizeof(uint32_t)};
    VkPipelineLayoutCreateInfo pli {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &d.dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pc;
    v.vkCreatePipelineLayout(d.dev, &pli, nullptr, &d.pl);
    auto tuberia = [&](const uint32_t * codigo, size_t bytes, VkPipeline & tub) {
        VkShaderModuleCreateInfo mi {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = bytes;
        mi.pCode = codigo;
        VkShaderModule mod;
        if (v.vkCreateShaderModule(d.dev, &mi, nullptr, &mod) != VK_SUCCESS) return false;
        VkComputePipelineCreateInfo ci {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = mod;
        ci.stage.pName = "main";
        ci.layout = d.pl;
        const bool ok = v.vkCreateComputePipelines(d.dev, VK_NULL_HANDLE, 1, &ci, nullptr, &tub) == VK_SUCCESS;
        v.vkDestroyShaderModule(d.dev, mod, nullptr);
        return ok;
    };
    for (const auto & s : kShadersMatvec) {
        VkPipeline tub;
        if (tuberia(s.codigo, s.bytes, tub)) d.tuberias[s.tipo] = tub;
        if (s.gemm && tuberia(s.gemm, s.bytes_gemm, tub)) d.tuberias_gemm[s.tipo] = tub;
    }
    if (!tuberia(kSilu, sizeof kSilu, d.tub_silu)) d.tub_silu = VK_NULL_HANDLE;  // sin ella, la FFN va por partes
    VkDescriptorPoolSize ps {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 * d.max_sets};
    VkDescriptorPoolCreateInfo dpi {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = d.max_sets;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    v.vkCreateDescriptorPool(d.dev, &dpi, nullptr, &d.pool);
    VkCommandPoolCreateInfo cpi {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = d.familia;
    v.vkCreateCommandPool(d.dev, &cpi, nullptr, &d.cpool);
    VkCommandBufferAllocateInfo cai {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = d.cpool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    v.vkAllocateCommandBuffers(d.dev, &cai, &d.cb);
    VkFenceCreateInfo fi {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    v.vkCreateFence(d.dev, &fi, nullptr, &d.valla);
    if (!d.crear_bufer(d.intercambio, 64ull << 20, true) || !d.crear_bufer(d.escala, 64ull << 20, true)) {
        err = "no memory for the GPU exchange buffers";
        return nullptr;
    }
    // Presupuesto de VRAM: lo pedido, o el 85% menos 512 MB para el escritorio.
    uint64_t vram = c->info_.vram;
    c->limite_ = limite_vram ? std::min(limite_vram, vram)
                             : (vram > (600ull << 20) ? (uint64_t) (vram * 0.85) - (512ull << 20) : vram / 2);
    // Velocidad del bus (PCIe): se sube una vez un bloque de 16 MB y se mide (el reparto del prompt la usa).
    if (BuferGpu * b = c->reservar(16ull << 20)) {
        std::vector<uint8_t> datos(16ull << 20, 1);
        c->subir(b, 0, datos.data(), datos.size());  // la primera vez también calienta
        const auto t0 = std::chrono::steady_clock::now();
        c->subir(b, 0, datos.data(), datos.size());
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ms > 0) c->bus_bytes_ms_ = (double) datos.size() / ms;
        c->liberar(b);
        c->est.bytes_subidos = 0;
    }
    return c;
}

Cocinero::~Cocinero() {
    if (!d_ || !d_->dev) return;
    Vk & v = vk();
    v.vkDeviceWaitIdle(d_->dev);
    d_->destruir_bufer(d_->intercambio);
    d_->destruir_bufer(d_->escala);
    if (d_->escala2.b) d_->destruir_bufer(d_->escala2);
    if (d_->valla2) v.vkDestroyFence(d_->dev, d_->valla2, nullptr);
    for (auto & [t, p] : d_->tuberias) v.vkDestroyPipeline(d_->dev, p, nullptr);
    for (auto & [t, p] : d_->tuberias_gemm) v.vkDestroyPipeline(d_->dev, p, nullptr);
    if (d_->tub_silu) v.vkDestroyPipeline(d_->dev, d_->tub_silu, nullptr);
    v.vkDestroyPipelineLayout(d_->dev, d_->pl, nullptr);
    v.vkDestroyDescriptorSetLayout(d_->dev, d_->dsl, nullptr);
    v.vkDestroyDescriptorPool(d_->dev, d_->pool, nullptr);
    v.vkDestroyFence(d_->dev, d_->valla, nullptr);
    v.vkDestroyCommandPool(d_->dev, d_->cpool, nullptr);
    v.vkDestroyDevice(d_->dev, nullptr);
    if (d_->inst) v.vkDestroyInstance(d_->inst, nullptr);
}

bool Cocinero::sabe(Tipo t) const { return d_->tuberias.count((int) t) != 0; }

BuferGpu * Cocinero::reservar(uint64_t bytes) {
    std::lock_guard<std::mutex> l(d_->mu);
    if (usada_ + bytes > limite_) return nullptr;
    auto * b = new BuferGpu();
    if (!d_->crear_bufer(*b, bytes, false)) {
        delete b;
        return nullptr;
    }
    usada_ += bytes;
    b->dueno = this;
    return b;
}

void Cocinero::liberar(BuferGpu * b) {
    if (!b) return;
    std::lock_guard<std::mutex> l(d_->mu);
    usada_ -= std::min(usada_, b->bytes);
    vk().vkDeviceWaitIdle(d_->dev);
    d_->destruir_bufer(*b);
    delete b;
}

void Cocinero::subir(BuferGpu * b, uint64_t off, const void * datos, uint64_t bytes) {
    std::lock_guard<std::mutex> l(d_->mu);
    Vk & v = vk();
    const uint8_t * src = (const uint8_t *) datos;
    while (bytes > 0) {
        const uint64_t n = std::min<uint64_t>(bytes, d_->escala.bytes);
        std::memcpy(d_->escala.mapa, src, n);  // el procesador lo pasa al búfer intermedio...
        d_->empezar();
        VkBufferCopy r {0, off, n};
        v.vkCmdCopyBuffer(d_->cb, d_->escala.b, b->b, 1, &r);  // ...y la gráfica lo copia a su memoria
        d_->enviar_y_esperar();
        src += n;
        off += n;
        bytes -= n;
        est.bytes_subidos += n;
    }
}

bool Cocinero::adelantar(const std::vector<SubidaGpu> & subidas) {
    if (subidas.empty()) return true;
    std::lock_guard<std::mutex> l(d_->mu);
    Vk & v = vk();
    if (!d_->escala2.b) {  // la primera vez: su búfer intermedio (64 MB), sus comandos y su valla
        if (!d_->crear_bufer(d_->escala2, 64ull << 20, true)) return false;
        VkCommandBufferAllocateInfo cai {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cai.commandPool = d_->cpool;
        cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cai.commandBufferCount = 1;
        VkFenceCreateInfo fi {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (v.vkAllocateCommandBuffers(d_->dev, &cai, &d_->cb2) != VK_SUCCESS || v.vkCreateFence(d_->dev, &fi, nullptr, &d_->valla2) != VK_SUCCESS)
            return false;
    }
    uint64_t total = 0;
    for (const SubidaGpu & x : subidas) total += (x.bytes + 255) & ~255ull;
    if (total > d_->escala2.bytes) return false;
    if (d_->adelanto_en_curso) {  // el anterior aún puede estar leyendo su búfer intermedio
        if (v.vkWaitForFences(d_->dev, 1, &d_->valla2, VK_TRUE, 60ull * 1000000000ull) != VK_SUCCESS) return false;
        d_->adelanto_en_curso = false;
    }
    std::vector<uint64_t> desde(subidas.size());
    uint64_t p = 0;
    for (size_t i = 0; i < subidas.size(); ++i) {
        std::memcpy((uint8_t *) d_->escala2.mapa + p, subidas[i].datos, subidas[i].bytes);
        desde[i] = p;
        p += (subidas[i].bytes + 255) & ~255ull;
    }
    v.vkResetCommandBuffer(d_->cb2, 0);
    VkCommandBufferBeginInfo bi {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    v.vkBeginCommandBuffer(d_->cb2, &bi);
    // Lo que la gráfica estuviera leyendo de esos búferes antes (cálculos de otras capas) termina antes de copiar.
    VkMemoryBarrier mb {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_HOST_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    v.vkCmdPipelineBarrier(d_->cb2, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb,
                           0, nullptr, 0, nullptr);
    for (size_t i = 0; i < subidas.size(); ++i) {
        VkBufferCopy r {desde[i], subidas[i].off, subidas[i].bytes};
        v.vkCmdCopyBuffer(d_->cb2, d_->escala2.b, subidas[i].b->b, 1, &r);
        est.bytes_subidos += subidas[i].bytes;
    }
    v.vkEndCommandBuffer(d_->cb2);
    VkSubmitInfo si {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &d_->cb2;
    v.vkResetFences(d_->dev, 1, &d_->valla2);
    if (v.vkQueueSubmit(d_->cola, 1, &si, d_->valla2) != VK_SUCCESS) return false;
    d_->adelanto_en_curso = true;
    d_->barrera_adelanto = true;
    ++est.envios;
    return true;
}

bool Cocinero::subir_peso(Peso & w) {
    if (w.vacio() || w.gpu || !sabe(w.tipo)) return false;
    if (w.ne[0] % 32 != 0) return false;
    const uint64_t bytes = (uint64_t) w.nb2 * (uint64_t) w.ne[2];
    if (bytes > info_.max_bufer || bytes >= (1ull << 32)) return false;  // demasiado grande para un solo búfer
    BuferGpu * b = reservar(bytes);
    if (!b) return false;
    subir(b, 0, w.datos, bytes);
    w.gpu = b;
    w.gpu_base = 0;
    return true;
}

Cocinero * Cocinero::dueno(const BuferGpu * b) { return b ? b->dueno : nullptr; }

void Cocinero::soltar_peso(Peso & w) {
    if (!w.gpu) return;
    if (w.gpu->dueno) w.gpu->dueno->liberar(w.gpu);
    w.gpu = nullptr;
    w.gpu_base = 0;
}

namespace {
// desde cuántos tokens a la vez compensa el matmul por bloques (CECE_GEMM_DESDE para probar)
const int kTokGemm = [] {
    const char * v = std::getenv("CECE_GEMM_DESDE");
    return v && *v ? std::max(1, std::atoi(v)) : 16;
}();
bool gemm_apagado() {
    static const bool no = std::getenv("CECE_NUCLEO_SIN_GEMM") != nullptr;
    return no;
}
}  // namespace

void Cocinero::matvec(const std::vector<Tarea> & tareas) {
    if (tareas.empty()) return;
    if (std::getenv("CECE_TRAZA_GPU")) {
        std::fprintf(stderr, "[gpu] matvec %zu:", tareas.size());
        for (const Tarea & t : tareas) std::fprintf(stderr, " %lldx%lld·%d", (long long) t.w->ne[0], (long long) t.w->ne[1], t.n_tok);
        std::fprintf(stderr, "\n");
    }
    // Si no cabe todo en el búfer de intercambio (o hay demasiadas tareas), se parte en dos envíos.
    uint64_t hace_falta = 0;
    for (const Tarea & t : tareas) {
        const int64_t filas = t.filas < 0 ? t.w->ne[1] - t.r0 : t.filas;
        hace_falta += ((uint64_t) (t.n_tok - 1) * t.ld_x + t.w->ne[0] + 64) + ((uint64_t) (t.n_tok - 1) * t.ld_y + t.r0 + filas + 64);
    }
    if (tareas.size() > 1 && (hace_falta * 4 > d_->intercambio.bytes || tareas.size() > d_->max_sets)) {
        const size_t mitad = tareas.size() / 2;
        matvec(std::vector<Tarea>(tareas.begin(), tareas.begin() + (long) mitad));
        matvec(std::vector<Tarea>(tareas.begin() + (long) mitad, tareas.end()));
        return;
    }
    std::lock_guard<std::mutex> l(d_->mu);
    Vk & v = vk();
    auto t0 = std::chrono::steady_clock::now();
    // Entradas en el búfer de intercambio (las que se repiten, una vez) y luego las salidas.
    float * base = (float *) d_->intercambio.mapa;
    const uint64_t cap = d_->intercambio.bytes / 4;
    uint64_t pos = 0;
    std::map<const float *, uint64_t> ya;
    std::vector<uint64_t> x_off(tareas.size()), y_off(tareas.size());
    for (size_t i = 0; i < tareas.size(); ++i) {
        const Tarea & t = tareas[i];
        const int64_t cols = t.w->ne[0];
        auto it = ya.find(t.x);
        if (it != ya.end()) {
            x_off[i] = it->second;
            continue;
        }
        const uint64_t n = (uint64_t) (t.n_tok - 1) * t.ld_x + cols;
        if (pos + n > cap) throw std::runtime_error("input too large for the GPU");
        std::memcpy(base + pos, t.x, n * 4);
        x_off[i] = pos;
        ya[t.x] = pos;
        pos += (n + 63) & ~63ull;
    }
    for (size_t i = 0; i < tareas.size(); ++i) {
        const Tarea & t = tareas[i];
        const int64_t filas = t.filas < 0 ? t.w->ne[1] - t.r0 : t.filas;
        const uint64_t n = (uint64_t) (t.n_tok - 1) * t.ld_y + t.r0 + filas;
        if (pos + n > cap) throw std::runtime_error("output too large for the GPU");
        y_off[i] = pos;
        pos += (n + 63) & ~63ull;
    }
    if (tareas.size() > d_->max_sets) throw std::runtime_error("too many tasks in one submit");
    v.vkResetDescriptorPool(d_->dev, d_->pool, 0);
    d_->empezar();
    d_->barrera(VK_ACCESS_HOST_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    for (size_t i = 0; i < tareas.size(); ++i) {
        const Tarea & t = tareas[i];
        const int64_t filas = t.filas < 0 ? t.w->ne[1] - t.r0 : t.filas;
        // Muchos tokens (leer el prompt): matmul por bloques, que descuantiza cada peso una sola vez para 32 tokens.
        if (d_->despachar(*t.w, x_off[i], t.ld_x, y_off[i], t.ld_y, t.n_tok, t.r0, filas, t.n_tok >= kTokGemm && !gemm_apagado()))
            ++est.gemm;
    }
    d_->barrera(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT);
    d_->enviar_y_esperar();
    for (size_t i = 0; i < tareas.size(); ++i) {
        const Tarea & t = tareas[i];
        const int64_t filas = t.filas < 0 ? t.w->ne[1] - t.r0 : t.filas;
        for (int k = 0; k < t.n_tok; ++k)
            std::memcpy(t.y + k * t.ld_y + t.r0, base + y_off[i] + (uint64_t) k * t.ld_y + t.r0, (size_t) filas * 4);
    }
    ++est.envios;
    est.tareas += tareas.size();
    est.ms_esperando += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void Cocinero::ffn(const std::vector<TareaFfn> & tareas, const std::vector<SubidaGpu> & subidas_in) {
    if (tareas.empty() && subidas_in.empty()) return;
    // Lo que no quepa en el búfer intermedio se sube antes, por partes (subidas muy grandes, raras).
    std::vector<SubidaGpu> subidas;
    {
        uint64_t total = 0;
        for (const SubidaGpu & x : subidas_in) {
            const uint64_t b = (x.bytes + 255) & ~255ull;
            if (total + b <= d_->escala.bytes) {
                subidas.push_back(x);
                total += b;
            } else {
                subir(x.b, x.off, x.datos, x.bytes);
            }
        }
    }
    if (!d_->tub_silu) {  // sin la activación en la gráfica: por partes, como antes
        if (!subidas.empty()) for (const SubidaGpu & x : subidas) subir(x.b, x.off, x.datos, x.bytes);
        for (const TareaFfn & t : tareas) {
            const int64_t F = t.gate_up ? t.gate_up->ne[1] / 2 : t.gate->ne[1], E = t.down->ne[1];
            std::vector<float> gu((size_t) t.m * 2 * F), a((size_t) t.m * F);
            if (t.gate_up) matvec({{t.gate_up, t.x, t.ld_x, gu.data(), 2 * F, t.m}});
            else matvec({{t.gate, t.x, t.ld_x, gu.data(), 2 * F, t.m}, {t.up, t.x, t.ld_x, gu.data() + F, 2 * F, t.m}});
            for (int i = 0; i < t.m; ++i)
                for (int64_t j = 0; j < F; ++j) {
                    const float g = gu[(size_t) i * 2 * F + j];
                    a[(size_t) i * F + j] = g / (1.0f + std::exp(-g)) * gu[(size_t) i * 2 * F + F + j];
                }
            matvec({{t.down, a.data(), F, t.y, t.ld_y, t.m}});
            (void) E;
        }
        return;
    }
    // Sitio en el búfer de intercambio: por tarea, la entrada, [gate|up], la activación y la salida.
    struct Sitio { uint64_t x, a, b, c; int64_t cols, F, E; };
    std::vector<Sitio> st(tareas.size());
    uint64_t pos = 0;
    auto reservar_f = [&](uint64_t n) { const uint64_t p = pos; pos += (n + 63) & ~63ull; return p; };
    for (size_t i = 0; i < tareas.size(); ++i) {
        const TareaFfn & t = tareas[i];
        Sitio & z = st[i];
        z.cols = t.gate_up ? t.gate_up->ne[0] : t.gate->ne[0];
        z.F = t.gate_up ? t.gate_up->ne[1] / 2 : t.gate->ne[1];
        z.E = t.down->ne[1];
        z.x = reservar_f((uint64_t) t.m * z.cols);
        z.a = reservar_f((uint64_t) t.m * 2 * z.F);
        z.b = reservar_f((uint64_t) t.m * z.F);
        z.c = reservar_f((uint64_t) t.m * z.E);
    }
    const uint64_t cap = d_->intercambio.bytes / 4;
    if (pos > cap || tareas.size() * 4 > d_->max_sets) {  // no cabe: en dos envíos (las subidas, en el primero)
        if (tareas.size() == 1) {  // una sola con muchos tokens (leer el prompt): por mitades de tokens
            const TareaFfn & t = tareas[0];
            if (t.m <= 1) throw std::runtime_error("FFN too large for the GPU");
            TareaFfn a = t, b = t;
            a.m = t.m / 2;
            b.m = t.m - a.m;
            b.x = t.x + (int64_t) a.m * t.ld_x;
            b.y = t.y + (int64_t) a.m * t.ld_y;
            ffn({a}, subidas);
            ffn({b}, {});
            return;
        }
        const size_t mitad = tareas.size() / 2;
        ffn(std::vector<TareaFfn>(tareas.begin(), tareas.begin() + (long) mitad), subidas);
        ffn(std::vector<TareaFfn>(tareas.begin() + (long) mitad, tareas.end()), {});
        return;
    }
    std::lock_guard<std::mutex> l(d_->mu);
    Vk & v = vk();
    auto t0 = std::chrono::steady_clock::now();
    float * base = (float *) d_->intercambio.mapa;
    for (size_t i = 0; i < tareas.size(); ++i)
        for (int k = 0; k < tareas[i].m; ++k)
            std::memcpy(base + st[i].x + (uint64_t) k * st[i].cols, tareas[i].x + k * tareas[i].ld_x, (size_t) st[i].cols * 4);
    std::vector<uint64_t> desde(subidas.size());
    {
        uint64_t p = 0;
        for (size_t i = 0; i < subidas.size(); ++i) {
            std::memcpy((uint8_t *) d_->escala.mapa + p, subidas[i].datos, subidas[i].bytes);  // el procesador al búfer intermedio
            desde[i] = p;
            p += (subidas[i].bytes + 255) & ~255ull;
        }
    }
    v.vkResetDescriptorPool(d_->dev, d_->pool, 0);
    d_->empezar();
    if (!subidas.empty()) {  // la gráfica copia los expertos nuevos a su memoria
        for (size_t i = 0; i < subidas.size(); ++i) {
            VkBufferCopy r {desde[i], subidas[i].off, subidas[i].bytes};
            v.vkCmdCopyBuffer(d_->cb, d_->escala.b, subidas[i].b->b, 1, &r);
            est.bytes_subidos += subidas[i].bytes;
        }
    }
    // (la barrera también alcanza a las copias por adelantado, que se enviaron antes a la misma cola)
    if (!subidas.empty() || d_->barrera_adelanto) {
        d_->barrera(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
        d_->barrera_adelanto = false;
    }
    d_->barrera(VK_ACCESS_HOST_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    const bool gemm_ok = !gemm_apagado();
    for (size_t i = 0; i < tareas.size(); ++i) {  // gate·up
        const TareaFfn & t = tareas[i];
        const Sitio & z = st[i];
        const bool gm = t.m >= kTokGemm && gemm_ok;
        if (t.gate_up) {
            est.gemm += d_->despachar(*t.gate_up, z.x, z.cols, z.a, 2 * z.F, t.m, 0, 2 * z.F, gm);
        } else {
            est.gemm += d_->despachar(*t.gate, z.x, z.cols, z.a, 2 * z.F, t.m, 0, z.F, gm);
            est.gemm += d_->despachar(*t.up, z.x, z.cols, z.a + z.F, 2 * z.F, t.m, 0, z.F, gm);
        }
    }
    d_->barrera(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    {  // activación
        VkDescriptorSet ds = d_->descriptor(d_->intercambio.b);
        v.vkCmdBindPipeline(d_->cb, VK_PIPELINE_BIND_POINT_COMPUTE, d_->tub_silu);
        v.vkCmdBindDescriptorSets(d_->cb, VK_PIPELINE_BIND_POINT_COMPUTE, d_->pl, 0, 1, &ds, 0, nullptr);
        for (size_t i = 0; i < tareas.size(); ++i) {
            const Sitio & z = st[i];
            uint32_t pcv[10] = {(uint32_t) z.a, (uint32_t) (2 * z.F), (uint32_t) z.F, (uint32_t) z.b, (uint32_t) z.F,
                                (uint32_t) tareas[i].m, 0, 0, 0, 0};
            v.vkCmdPushConstants(d_->cb, d_->pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pcv, pcv);
            v.vkCmdDispatch(d_->cb, (uint32_t) ((z.F + 255) / 256), (uint32_t) tareas[i].m, 1);
        }
    }
    d_->barrera(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    for (size_t i = 0; i < tareas.size(); ++i) {  // down
        const Sitio & z = st[i];
        est.gemm += d_->despachar(*tareas[i].down, z.b, z.F, z.c, z.E, tareas[i].m, 0, z.E, tareas[i].m >= kTokGemm && gemm_ok);
    }
    d_->barrera(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT);
    d_->enviar_y_esperar();
    for (size_t i = 0; i < tareas.size(); ++i)
        for (int k = 0; k < tareas[i].m; ++k)
            std::memcpy(tareas[i].y + k * tareas[i].ld_y, base + st[i].c + (uint64_t) k * st[i].E, (size_t) st[i].E * 4);
    ++est.envios;
    est.tareas += tareas.size();
    est.ms_esperando += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

// ---------------------------------------------------------------- gancho para matmul()
namespace {
Cocinero * g_cocinero = nullptr;
bool matmul_en_gpu(const Peso & w, const float * x, int64_t ld_x, float * y, int64_t ld_y, int n_tok, int64_t matriz,
                   int64_t r0, int64_t filas) {
    if (!w.gpu || !w.gpu->dueno) return false;
    Cocinero * c = w.gpu->dueno;  // cada peso se calcula en la gráfica donde está
    Peso v = w;
    v.gpu_base = w.gpu_base + (uint64_t) matriz * w.nb2;
    Cocinero::Tarea t {&v, x, ld_x, y, ld_y, n_tok, r0, filas};
    // Lotes grandes por partes (para que quepan en el búfer de intercambio)
    if ((uint64_t) n_tok * (uint64_t) (std::max(ld_x, ld_y) + 64) * 4 > (24ull << 20)) {
        const int paso = std::max(1, (int) ((24ull << 20) / ((uint64_t) (std::max(ld_x, ld_y) + 64) * 4)));
        for (int i = 0; i < n_tok; i += paso) {
            Cocinero::Tarea p = t;
            p.x = x + (int64_t) i * ld_x;
            p.y = y + (int64_t) i * ld_y;
            p.n_tok = std::min(paso, n_tok - i);
            c->matvec({p});
        }
        return true;
    }
    c->matvec({t});
    return true;
}

// ⚡ Varias matrices por el mismo vector (q, k y v) en un solo envío si están todas en la misma gráfica.
bool matmul_varios_en_gpu(const Peso * const * w, float * const * y, int nw, const float * x, int n_tok) {
    if (nw <= 0 || !w[0]->gpu || !w[0]->gpu->dueno) return false;
    Cocinero * c = w[0]->gpu->dueno;
    uint64_t floats = (uint64_t) n_tok * (uint64_t) w[0]->ne[0];
    std::vector<Cocinero::Tarea> ts;
    for (int i = 0; i < nw; ++i) {
        if (!w[i]->gpu || w[i]->gpu->dueno != c || w[i]->ne[0] != w[0]->ne[0] || w[i]->ne[2] != 1) return false;
        ts.push_back({w[i], x, w[i]->ne[0], y[i], w[i]->ne[1], n_tok});
        floats += (uint64_t) n_tok * (uint64_t) w[i]->ne[1];
    }
    if (floats * 4 > (24ull << 20)) return false;  // mucho prompt: una a una (cada una se parte por tokens)
    c->matvec(ts);
    return true;
}
}  // namespace

Cocinero * dueno_de(const Peso & w) { return w.gpu ? w.gpu->dueno : nullptr; }

namespace {
void conectar(bool si) {
    g_matmul_gpu = si ? matmul_en_gpu : nullptr;
    g_matmul_gpu_varios = si ? matmul_varios_en_gpu : nullptr;
}
}  // namespace

void usar_cocinero(Cocinero * c) {
    g_cocinero = c;
    conectar(c != nullptr);
}

void usar_cocineros(const std::vector<Cocinero *> & cs) {
    g_cocinero = cs.empty() ? nullptr : cs.front();
    conectar(!cs.empty());
}

Cocinero * cocinero_activo() { return g_cocinero; }

}  // namespace cece::nucleo
