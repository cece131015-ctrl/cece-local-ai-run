// cece_lote.rs - 📚 leer deprisa: las matrices por muchas palabras a la vez (lo añade cmake/fast.cmake al motor de Fast Motor).
//
// Al leer, la tarjeta hace casi todo el trabajo en cuatro programas (moe_gu, moe_down, mm y mm_c4).  Hacían las cuentas de una en una, y siempre para 64
// palabras por experto aunque solo le tocaran cinco.  shaders/cece_lote.glsl hace las mismas con lo que hay, y con las unidades de matrices de la tarjeta si
// las tiene.
use crate::hw::gpu::Vk;
use ash::vk;

/// Lo que sabe hacer la tarjeta con matrices de 16×16×16 en 16 bits.
#[derive(Clone, Copy, Default, Debug)]
pub struct Matrices {
    pub hay: bool,
    pub en32: bool, // (sumando en 32 bits; si no, en 16)
    pub hueco: u32, // (memoria de cada grupo de hilos)
    pub hilos: u32, // (cuántos van juntos)
}

impl Matrices {
    pub fn mira(v: &Vk, pd: vk::PhysicalDevice, ext: bool) -> Matrices {
        let inst = &v.instance;
        let mut m = Matrices::default();
        let mut p11 = vk::PhysicalDeviceVulkan11Properties::default();
        let props = unsafe { inst.get_physical_device_properties(pd) };
        m.hueco = props.limits.max_compute_shared_memory_size;
        if props.api_version >= vk::API_VERSION_1_2 {
            let mut p = vk::PhysicalDeviceProperties2::default().push_next(&mut p11);
            unsafe { inst.get_physical_device_properties2(pd, &mut p) };
            m.hilos = p11.subgroup_size;
        }
        if !ext || cfg!(target_os = "macos") || std::env::var("LMX_NOMATRICES").is_ok() {
            return m;
        }
        let mut f12 = vk::PhysicalDeviceVulkan12Features::default();
        let mut fm = vk::PhysicalDeviceCooperativeMatrixFeaturesKHR::default();
        let mut f = vk::PhysicalDeviceFeatures2::default().push_next(&mut f12).push_next(&mut fm);
        unsafe { inst.get_physical_device_features2(pd, &mut f) };
        if fm.cooperative_matrix != vk::TRUE || f12.shader_float16 != vk::TRUE || f12.vulkan_memory_model != vk::TRUE {
            return m;
        }
        let q = ash::khr::cooperative_matrix::Instance::new(&v._entry, inst);
        let f16 = vk::ComponentTypeKHR::FLOAT16;
        for x in unsafe { q.get_physical_device_cooperative_matrix_properties(pd) }.unwrap_or_default() {
            if std::env::var("LMX_WARMLOG").is_ok() {
                eprintln!("  matrices: {}x{}x{} {}·{}+{}={} s{}", x.m_size, x.n_size, x.k_size, x.a_type.as_raw(), x.b_type.as_raw(), x.c_type.as_raw(), x.result_type.as_raw(), x.scope.as_raw());
            }
            if x.scope == vk::ScopeKHR::SUBGROUP && (x.m_size, x.n_size, x.k_size) == (16, 16, 16) && x.a_type == f16 && x.b_type == f16 && x.c_type == x.result_type {
                m.hay |= x.c_type == f16 || x.c_type == vk::ComponentTypeKHR::FLOAT32;
                m.en32 |= x.c_type == vk::ComponentTypeKHR::FLOAT32;
            }
        }
        m
    }
}
