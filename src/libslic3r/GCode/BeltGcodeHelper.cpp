#include "BeltGcodeHelper.hpp"
#include "../Print.hpp"
#include "../Layer.hpp"
#include "../Support/SupportLayer.hpp"
#include "../Point.hpp"
#include "../BoundingBox.hpp"
#include "../PrintConfig.hpp"
#include <boost/log/trivial.hpp>

namespace Slic3r {

// PrintObjectProxy implementation
BeltGcodeHelper::PrintObjectProxy::PrintObjectProxy(const PrintObject* original) : m_original(original) {
    if (!original) {
        throw std::invalid_argument("PrintObjectProxy: original cannot be null");
    }
    
    // Store object address for debugging copied objects
    m_object_address = reinterpret_cast<uintptr_t>(original);
    
    BOOST_LOG_TRIVIAL(debug) << "PrintObjectProxy created for object at address: 0x" 
                            << std::hex << m_object_address << std::dec;
}

size_t BeltGcodeHelper::PrintObjectProxy::get_id() const {
    return m_original ? m_original->get_id() : 0;
}

const Vec3crd& BeltGcodeHelper::PrintObjectProxy::size() const {
    if (!m_original) {
        static Vec3crd empty_size = Vec3crd::Zero();
        return empty_size;
    }
    return m_original->size();
}

const PrintObjectConfig& BeltGcodeHelper::PrintObjectProxy::config() const {
    if (!m_original) {
        throw std::runtime_error("PrintObjectProxy: Cannot access config() on null original object");
    }
    return m_original->config();
}

const Transform3d& BeltGcodeHelper::PrintObjectProxy::trafo() const {
    if (!m_original) {
        static Transform3d identity = Transform3d::Identity();
        return identity;
    }
    return m_original->trafo();
}

const Point& BeltGcodeHelper::PrintObjectProxy::center_offset() const {
    if (!m_original) {
        static Point zero_point = Point(0, 0);
        return zero_point;
    }
    return m_original->center_offset();
}

const std::vector<PrintInstance>& BeltGcodeHelper::PrintObjectProxy::instances() const {
    if (!m_original) {
        static std::vector<PrintInstance> empty_instances;
        return empty_instances;
    }
    return m_original->instances();
}

Print* BeltGcodeHelper::PrintObjectProxy::print() const {
    return m_original ? const_cast<Print*>(m_original->print()) : nullptr;
}

ModelObject* BeltGcodeHelper::PrintObjectProxy::model_object() const {
    return m_original ? const_cast<ModelObject*>(m_original->model_object()) : nullptr;
}

double BeltGcodeHelper::PrintObjectProxy::max_z() const {
    return m_original ? m_original->max_z() : 0.0;
}

coord_t BeltGcodeHelper::PrintObjectProxy::height() const {
    return m_original ? m_original->height() : 0;
}

BoundingBox BeltGcodeHelper::PrintObjectProxy::bounding_box() const {
    if (!m_original) {
        return BoundingBox();
    }
    return m_original->bounding_box();
}

const PrintObject* BeltGcodeHelper::PrintObjectProxy::get_original() const {
    return m_original;
}

PrintObject* BeltGcodeHelper::PrintObjectProxy::as_print_object() const {
    // 注意：这里返回非const指针，但实际上我们不会修改原始对象
    // 只是Layer构造函数需要非const PrintObject*
    return const_cast<PrintObject*>(m_original);
}

// Deep copy functions implementation
std::unique_ptr<LayerRegion, BeltGcodeHelper::LayerRegionDeleter> 
BeltGcodeHelper::deep_copy_layer_region(const LayerRegion* original, Layer* new_layer) {
    if (!original) {
        BOOST_LOG_TRIVIAL(debug) << "deep_copy_layer_region: original is null, returning null";
        return nullptr;
    }
    
    if (!new_layer) {
        BOOST_LOG_TRIVIAL(error) << "deep_copy_layer_region: new_layer is null!";
        return nullptr;
    }
    
    try {
        // 获取原始区域指针
        const PrintRegion* region_ptr = &original->region();
        if (!region_ptr) {
            BOOST_LOG_TRIVIAL(error) << "deep_copy_layer_region: original->region() is null!";
            return nullptr;
        }
        
        // 创建新的LayerRegion对象
        std::unique_ptr<LayerRegion, LayerRegionDeleter> new_region(new LayerRegion(new_layer, region_ptr));
        if (!new_region) {
            BOOST_LOG_TRIVIAL(error) << "deep_copy_layer_region: Failed to create new LayerRegion!";
            return nullptr;
        }
        
        // 深拷贝数据
        new_region->slices = original->slices;
        new_region->raw_slices = original->raw_slices;
        new_region->thin_fills = original->thin_fills;
        new_region->fill_expolygons = original->fill_expolygons;
        new_region->fill_surfaces = original->fill_surfaces;
        new_region->perimeters = original->perimeters;
        new_region->fills = original->fills;
        
        // 拷贝其他可能的属性
        if (!original->fill_no_overlap_expolygons.empty()) {
            new_region->fill_no_overlap_expolygons = original->fill_no_overlap_expolygons;
        }
        if (!original->unsupported_bridge_edges.empty()) {
            new_region->unsupported_bridge_edges = original->unsupported_bridge_edges;
        }
        
        BOOST_LOG_TRIVIAL(debug) << "deep_copy_layer_region: Successfully copied LayerRegion";
        return new_region;
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "deep_copy_layer_region: Exception during data copy: " << e.what();
        return nullptr;
    }
}

std::unique_ptr<Layer, BeltGcodeHelper::LayerDeleter> 
BeltGcodeHelper::deep_copy_layer(const Layer* original, PrintObjectProxy* proxy_object) {
    if (!original) {
        BOOST_LOG_TRIVIAL(debug) << "deep_copy_layer: original is null, returning null";
        return nullptr;
    }
    
    if (!proxy_object) {
        BOOST_LOG_TRIVIAL(error) << "deep_copy_layer: proxy_object is null!";
        return nullptr;
    }
    
    try {
        // 获取PrintObject指针
        PrintObject* print_object = proxy_object->as_print_object();
        if (!print_object) {
            BOOST_LOG_TRIVIAL(error) << "deep_copy_layer: proxy_object->as_print_object() returned null!";
            return nullptr;
        }
        
        // 创建新的Layer对象
        std::unique_ptr<Layer, LayerDeleter> new_layer(
            new Layer(original->id(), print_object, original->height, 
                     original->print_z, original->slice_z));
        
        BOOST_LOG_TRIVIAL(debug) << "deep_copy_layer: Created copy of layer " << original->id()
                                << " with height " << original->height
                                << ", print_z " << original->print_z
                                << ", slice_z " << original->slice_z;
        
        // 拷贝Layer的基本数据
        new_layer->slicing_errors = original->slicing_errors;
        new_layer->lslices = original->lslices;
        new_layer->lslices_extrudable = original->lslices_extrudable;
        new_layer->lslices_bboxes = original->lslices_bboxes;
        new_layer->loverhangs = original->loverhangs;
        new_layer->loverhangs_bbox = original->loverhangs_bbox;
        new_layer->vertical_brim_paths = original->vertical_brim_paths;
        
        // 深拷贝所有LayerRegion对象
        size_t successful_regions = 0;
        for (size_t i = 0; i < original->region_count(); ++i) {
            const LayerRegion* region = original->get_region(i);
            if (!region) {
                BOOST_LOG_TRIVIAL(warning) << "deep_copy_layer: Skipping null LayerRegion";
                continue;
            }
            
            auto new_region = BeltGcodeHelper::deep_copy_layer_region(region, new_layer.get());
            if (new_region) {
                try {
                    // 将新区域的所有权转移给新层
                    LayerRegion* region_ptr = new_region.release();
                    new_layer->m_regions.push_back(region_ptr);
                    ++successful_regions;
                    
                } catch (const std::exception& e) {
                    BOOST_LOG_TRIVIAL(error) << "deep_copy_layer: Exception during LayerRegion ownership transfer: " << e.what();
                    // 如果转移失败，确保释放内存
                    new_region.reset();
                }
            } else {
                BOOST_LOG_TRIVIAL(warning) << "deep_copy_layer: Failed to copy LayerRegion";
            }
        }
        
        if (successful_regions == 0 && original->region_count() > 0) {
            BOOST_LOG_TRIVIAL(warning) << "deep_copy_layer: No regions copied successfully (original had " 
                                      << original->region_count() << " regions)";
        }
        
        return new_layer;
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "deep_copy_layer: Exception: " << e.what();
        return nullptr;
    }
}

std::unique_ptr<SupportLayer, BeltGcodeHelper::SupportLayerDeleter> 
BeltGcodeHelper::deep_copy_support_layer(const SupportLayer* original, PrintObjectProxy* proxy_object) {
    if (!original) {
        BOOST_LOG_TRIVIAL(debug) << "deep_copy_support_layer: original is null, returning null";
        return nullptr;
    }
    
    if (!proxy_object) {
        BOOST_LOG_TRIVIAL(error) << "deep_copy_support_layer: proxy_object is null!";
        return nullptr;
    }
    
    try {
        PrintObject* print_object = proxy_object->as_print_object();
        if (!print_object) {
            BOOST_LOG_TRIVIAL(error) << "deep_copy_support_layer: proxy_object->as_print_object() returned null!";
            return nullptr;
        }
        
        // 创建新的SupportLayer对象
        std::unique_ptr<SupportLayer, SupportLayerDeleter> new_layer(
            new SupportLayer(original->id(), original->interface_id(), print_object,
                           original->height, original->print_z, original->slice_z));
        
        BOOST_LOG_TRIVIAL(debug) << "deep_copy_support_layer: Created copy of support layer " << original->id()
                                << " with interface_id " << original->interface_id()
                                << ", height " << original->height
                                << ", print_z " << original->print_z
                                << ", slice_z " << original->slice_z;
        
        // 拷贝Layer基类数据
        new_layer->slicing_errors = original->slicing_errors;
        new_layer->lslices = original->lslices;
        new_layer->lslices_extrudable = original->lslices_extrudable;
        new_layer->lslices_bboxes = original->lslices_bboxes;
        new_layer->loverhangs = original->loverhangs;
        new_layer->loverhangs_bbox = original->loverhangs_bbox;
        new_layer->vertical_brim_paths = original->vertical_brim_paths;
        
        // 拷贝SupportLayer特有数据
        new_layer->support_islands = original->support_islands;
        new_layer->support_fills = original->support_fills;
        new_layer->support_type = original->support_type;
        new_layer->base_areas = original->base_areas;
        
        // 拷贝树形支撑相关数据
        if (original->roof_areas.size() > 0) new_layer->roof_areas = original->roof_areas;
        if (original->roof_1st_layer.size() > 0) new_layer->roof_1st_layer = original->roof_1st_layer;
        if (original->floor_areas.size() > 0) new_layer->floor_areas = original->floor_areas;
        if (original->roof_gap_areas.size() > 0) new_layer->roof_gap_areas = original->roof_gap_areas;
        
        // 深拷贝所有LayerRegion对象
        size_t successful_regions = 0;
        for (size_t i = 0; i < original->region_count(); ++i) {
            const LayerRegion* region = original->get_region(i);
            if (!region) {
                BOOST_LOG_TRIVIAL(warning) << "deep_copy_support_layer: Skipping null LayerRegion";
                continue;
            }
            
            auto new_region = BeltGcodeHelper::deep_copy_layer_region(region, new_layer.get());
            if (new_region) {
                try {
                    LayerRegion* region_ptr = new_region.release();
                    new_layer->m_regions.push_back(region_ptr);
                    ++successful_regions;
                    
                } catch (const std::exception& e) {
                    BOOST_LOG_TRIVIAL(error) << "deep_copy_support_layer: Exception during LayerRegion ownership transfer: " << e.what();
                    new_region.reset();
                }
            } else {
                BOOST_LOG_TRIVIAL(warning) << "deep_copy_support_layer: Failed to copy LayerRegion";
            }
        }
        
        if (successful_regions == 0 && original->region_count() > 0) {
            BOOST_LOG_TRIVIAL(warning) << "deep_copy_support_layer: No regions copied successfully (original had " 
                                      << original->region_count() << " regions)";
        }
        
        return new_layer;
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "deep_copy_support_layer: Exception: " << e.what();
        return nullptr;
    }
}

} // namespace Slic3r
