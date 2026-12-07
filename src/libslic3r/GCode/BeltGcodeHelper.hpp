#ifndef SLIC3R_BELTGCODEHELPER_HPP
#define SLIC3R_BELTGCODEHELPER_HPP

#include "../libslic3r.h"
#include <memory>
#include <vector>

// Include basic types needed for interface
#include "../Point.hpp"
#include "../BoundingBox.hpp"

namespace Slic3r {

// Forward declarations
class PrintObject;
class Layer;
class SupportLayer;
class LayerRegion;
class PrintRegion;
class Print;
class ModelObject;
class PrintObjectConfig;
struct PrintInstance;

/**
 * @brief BeltGcodeHelper - 专门处理带式打印机相关的Gcode层处理功能
 * 
 * 这个类包含了用于深拷贝Layer对象和管理临时对象的所有功能，
 * 主要用于带式打印机的Gcode生成过程中。
 */
class BeltGcodeHelper {
public:
    // Custom deleters for Layer, SupportLayer and LayerRegion to access protected destructors
    struct LayerDeleter {
        void operator()(Layer* ptr) const { delete ptr; }
    };
    
    struct SupportLayerDeleter {
        void operator()(SupportLayer* ptr) const { delete ptr; }
    };
    
    struct LayerRegionDeleter {
        void operator()(LayerRegion* ptr) const { delete ptr; }
    };

    /**
     * @brief PrintObjectProxy - A safe proxy that stores original PrintObject pointer
     * 
     * 这个代理类用于安全地访问PrintObject的方法，避免在深拷贝过程中
     * 出现悬挂指针等问题。
     */
    class PrintObjectProxy {
    private:
        const PrintObject* m_original;  // Store pointer to original object
        uintptr_t m_object_address;     // Store object address for debugging copied objects
        
    public:
        PrintObjectProxy(const PrintObject* original);
        ~PrintObjectProxy() = default;
        
        // Delegate all methods to the original object
        size_t get_id() const;
        const Vec3crd& size() const;
        const PrintObjectConfig& config() const;
        const Transform3d& trafo() const;
        const Point& center_offset() const;
        const std::vector<PrintInstance>& instances() const;
        Print* print() const;
        ModelObject* model_object() const;
        double max_z() const;
        coord_t height() const;
        BoundingBox bounding_box() const;
        
        // Safe access to original object
        const PrintObject* get_original() const;
        PrintObject* as_print_object() const;
    };

public:
    BeltGcodeHelper() = default;
    ~BeltGcodeHelper() = default;

    // Deep copy functions for Layer and SupportLayer
    static std::unique_ptr<LayerRegion, LayerRegionDeleter> deep_copy_layer_region(
        const LayerRegion* original, Layer* new_layer);
    
    static std::unique_ptr<Layer, LayerDeleter> deep_copy_layer(
        const Layer* original, PrintObjectProxy* proxy_object);
    
    static std::unique_ptr<SupportLayer, SupportLayerDeleter> deep_copy_support_layer(
        const SupportLayer* original, PrintObjectProxy* proxy_object);

    // Temporary objects management for layer deep copying
    std::vector<std::unique_ptr<PrintObjectProxy>> m_temp_proxy_objects;
    std::vector<std::unique_ptr<Layer, LayerDeleter>> m_temp_object_layers;
    std::vector<std::unique_ptr<SupportLayer, SupportLayerDeleter>> m_temp_support_layers;

    /**
     * @brief 清理所有临时对象
     * 
     * 在Gcode生成完成后调用，释放所有临时创建的Layer对象和代理对象
     */
    void clear_temp_objects() {
        m_temp_proxy_objects.clear();
        m_temp_object_layers.clear();
        m_temp_support_layers.clear();
    }

    /**
     * @brief 获取临时对象的统计信息
     * 
     * @return 包含各类临时对象数量的结构体
     */
    struct TempObjectStats {
        size_t proxy_objects_count;
        size_t object_layers_count;
        size_t support_layers_count;
        
        TempObjectStats(size_t proxies, size_t layers, size_t support_layers)
            : proxy_objects_count(proxies), object_layers_count(layers), support_layers_count(support_layers) {}
    };
    
    TempObjectStats get_temp_object_stats() const {
        return TempObjectStats(
            m_temp_proxy_objects.size(),
            m_temp_object_layers.size(), 
            m_temp_support_layers.size()
        );
    }
    
    /**
     * @brief 预留临时对象容量
     * 
     * 为了提高性能，可以预先分配足够的容量避免频繁的内存重分配
     */
    void reserve_temp_objects_capacity(size_t proxy_count, size_t layer_count, size_t support_count) {
        m_temp_proxy_objects.reserve(proxy_count);
        m_temp_object_layers.reserve(layer_count);
        m_temp_support_layers.reserve(support_count);
    }

private:
    // 防止拷贝，这些对象应该是唯一的
    BeltGcodeHelper(const BeltGcodeHelper&) = delete;
    BeltGcodeHelper& operator=(const BeltGcodeHelper&) = delete;
};

} // namespace Slic3r

#endif // SLIC3R_BELTGCODEHELPER_HPP