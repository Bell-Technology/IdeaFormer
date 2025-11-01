#ifndef BELT_SUPPORT_FILL_PROCESSOR_HPP
#define BELT_SUPPORT_FILL_PROCESSOR_HPP

#include "BeltSupportSurfaceGenerator.hpp"
#include "BeltSupportDebug.hpp"  // 🔍 调试支持
#include "Fill/Fill.hpp"
#include "Layer.hpp"
#include "ExtrusionEntity.hpp"
#include "tbb/parallel_for.h"
#include "tbb/blocked_range.h"
#include <algorithm>  // 包含std::max, std::min
#include <boost/log/trivial.hpp>  // 包含日志功能

namespace Slic3r {

class BeltSupportFillProcessor {
private:
    PrintObject* m_object;
    BeltSupportFillConfig m_config;
    BeltSupportDebug* m_debug = nullptr;  // 🔍 调试对象
    
public:
    BeltSupportFillProcessor(PrintObject* object) 
        : m_object(object) {
        // 从配置加载参数
        m_config.load_from_config(object->config());
    }
    
    /*!
     * \brief 处理单层支撑填充
     * \param layer 支撑层
     * \param support_areas 支撑区域
     */
    void process_layer_support_fill(SupportLayer* layer, const ExPolygons& support_areas) {
        // 🔍 安全检查
        if (!layer) {
            BOOST_LOG_TRIVIAL(error) << "Belt Support Fill - layer is null!";
            return;
        }
        
        if (!m_object) {
            BOOST_LOG_TRIVIAL(error) << "Belt Support Fill - m_object is null!";
            return;
        }
        
        if (support_areas.empty()) {
            BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - No support areas for layer " << layer->id();
            return;
        }
        
        try {
            BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Processing layer " << layer->id() 
                                    << " with " << support_areas.size() << " support areas";
            
            // 🆕 1. 应用XY spacing - 内缩支撑区域，创建水平间隙
            ExPolygons adjusted_areas = support_areas;
            if (m_config.xy_spacing > 0.0) {
                // 内缩支撑区域，创建XY间隙
                adjusted_areas = offset_ex(support_areas, -scale_(m_config.xy_spacing));
                
                BOOST_LOG_TRIVIAL(info) << "Belt Support Fill - Applied XY spacing: " << m_config.xy_spacing 
                                       << "mm, areas reduced from " << support_areas.size() 
                                       << " to " << adjusted_areas.size();
                
                // 如果内缩后没有区域了，跳过该层
                if (adjusted_areas.empty()) {
                    BOOST_LOG_TRIVIAL(warning) << "Belt Support Fill - Layer " << layer->id() 
                                              << " has no areas after XY spacing";
                    return;
                }
            }
            
            // 2. 🎯 对调整后的支撑区域进行边界扩展
            double extrusion_width = std::max(0.1, m_config.extrusion_width > 0 ? m_config.extrusion_width : 0.4);
            
            BOOST_LOG_TRIVIAL(warning) << "🧪 Belt Support Fill - TESTING: Force expanding all boundaries by " 
                                      << (extrusion_width / 2.0) << "mm";
            
            // 使用调整后的区域创建支撑表面
            std::vector<Surface> support_surfaces = BeltSupportSurfaceGenerator::create_support_surfaces_with_expansion(
                adjusted_areas, layer->height, extrusion_width, stInternal  // 使用完整挤出宽度进行扩展
            );
            
            if (support_surfaces.empty()) {
                BOOST_LOG_TRIVIAL(warning) << "Belt Support Fill - No surfaces created for layer " << layer->id();
                return;
            }
            
            BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Created " << support_surfaces.size() << " surfaces";
            
            // 🔍 验证边界处理效果（使用调整后的区域）
            if (m_config.enable_boundary_expansion) {
                BeltSupportSurfaceGenerator::validate_boundary_processing(
                    adjusted_areas, support_surfaces, extrusion_width
                );
            }
            
            // 🔍 调试：保存Surface转换结果（使用调整后的区域）
            if (m_debug && m_debug->is_enabled()) {
                m_debug->save_surface_conversion(layer->id(), adjusted_areas, support_surfaces);
            }
            
            // 2. 创建填充参数
            SupportParameters support_params(*m_object);
            FillParams fill_params = BeltSupportSurfaceGenerator::create_support_fill_params(
                support_params, m_config
            );
            
            // 🔍 调试：保存填充参数
            if (m_debug && m_debug->is_enabled()) {
                m_debug->save_fill_parameters(layer->id(), fill_params, stInternal);
            }
            
            // 3. 为每个Surface生成填充
            for (size_t surface_idx = 0; surface_idx < support_surfaces.size(); ++surface_idx) {
                const Surface& surface = support_surfaces[surface_idx];
                BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Processing surface " << surface_idx;
                process_single_surface_fill(layer, surface, fill_params, surface_idx);
            }
            
            BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Layer " << layer->id() << " processing completed";
            
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "Belt Support Fill - Exception in process_layer_support_fill for layer " 
                                    << layer->id() << ": " << e.what();
            throw;
        }
    }
    
    /*!
     * \brief 处理单个Surface的填充
     */
    void process_single_surface_fill(
        SupportLayer* layer, 
        const Surface& surface, 
        const FillParams& fill_params,
        size_t surface_idx = 0  // 🔍 调试用：Surface索引
    ) {
        // 🔍 安全检查
        if (!layer) {
            BOOST_LOG_TRIVIAL(error) << "Belt Support Fill - layer is null in process_single_surface_fill!";
            return;
        }
        
        try {
            BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Creating filler for pattern: " << fill_params.pattern;
            
            // 1. 创建填充器
            std::unique_ptr<Fill> filler(Fill::new_from_type(fill_params.pattern));
            if (!filler) {
                BOOST_LOG_TRIVIAL(warning) << "Belt Support - Failed to create filler for pattern: " 
                                           << fill_params.pattern;
                return;
            }
            
            BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Filler created successfully";
            
            // 2. 配置填充器
            BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Configuring filler";
            configure_filler(filler.get(), layer, fill_params);
            
            // 3. 生成填充路径
            BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Generating fill surface";
            Polylines polylines = filler->fill_surface(&surface, fill_params);
            
            BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Generated " << polylines.size() << " polylines";
            
            if (polylines.empty()) {
                BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - No polylines generated for surface " << surface_idx;
                return;
            }
            
            // 🔍 调试：保存生成的填充线
            if (m_debug && m_debug->is_enabled()) {
                m_debug->save_fill_polylines(layer->id(), surface_idx, polylines, fill_params.pattern);
            }
            
            // 4. 转换为挤出实体
            BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Converting to extrusion entities";
            convert_polylines_to_extrusion_entities(layer, polylines, fill_params);
            
            BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Surface " << surface_idx << " processing completed";
            
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "Belt Support Fill - Exception in process_single_surface_fill for surface " 
                                    << surface_idx << ": " << e.what();
            throw;
        }
    }
    
    /*!
     * \brief 配置填充器
     */
    void configure_filler(Fill* filler, SupportLayer* layer, const FillParams& fill_params) {
        // 基础配置
        filler->set_bounding_box(m_object->bounding_box());
        filler->layer_id = layer->id();
        filler->z = layer->print_z;
        
        // 🔧 关键修复：正确设置spacing，防止除零错误
        // 根据密度和挤出宽度计算合适的spacing
        double extrusion_width = std::max(0.1, std::min(2.0, 
            m_config.extrusion_width > 0 ? m_config.extrusion_width : 0.4)); // 默认0.4mm，限制在0.1-2.0mm
        double density = std::max(0.01, std::min(1.0, m_config.density / 100.0)); // 确保密度在1%-100%范围内
        
        // 计算spacing，确保不为零
        double calculated_spacing = extrusion_width / density;
        filler->spacing = std::max(0.1, calculated_spacing); // 最小spacing为0.1mm，防止除零
        
        // 🔍 调试信息
        BOOST_LOG_TRIVIAL(debug) << "Belt Support Fill - Spacing calculation: "
                                << "extrusion_width=" << extrusion_width 
                                << ", density=" << density 
                                << ", spacing=" << filler->spacing;
        
        filler->angle = Geometry::deg2rad(m_config.angle);
        
        // 连接参数
        filler->link_max_length = fill_params.anchor_length_max;
        filler->loop_clipping = scale_(0.1);  // 0.1mm裁剪
        
        // 配置引用
        filler->print_config = &m_object->print()->config();
        filler->print_object_config = &m_object->config();
        
        // 特殊填充模式配置
        configure_special_fill_modes(filler, fill_params);
    }
    
    /*!
     * \brief 配置特殊填充模式
     */
    void configure_special_fill_modes(Fill* filler, const FillParams& fill_params) {
        // 同心填充配置（暂时注释掉，因为FillConcentric可能未定义）
        /*
        if (fill_params.pattern == ipConcentric) {
            FillConcentric* concentric_filler = dynamic_cast<FillConcentric*>(filler);
            if (concentric_filler) {
                concentric_filler->print_config = &m_object->print()->config();
                concentric_filler->print_object_config = &m_object->config();
            }
        }
        */
        
        // 蜂窝填充配置
        if (fill_params.pattern == ipHoneycomb || fill_params.pattern == ip3DHoneycomb) {
            // 蜂窝填充的特殊参数
            filler->spacing *= 1.2;  // 蜂窝填充间距调整
        }
        
        // 自适应填充配置
        if (fill_params.pattern == ipAdaptiveCubic) {
            // 需要八叉树支持，这里可以传入nullptr或创建简单的八叉树
            filler->adapt_fill_octree = nullptr;  // 简化处理
        }
    }
    
    /*!
     * \brief 将填充路径转换为挤出实体
     */
    void convert_polylines_to_extrusion_entities(
        SupportLayer* layer, 
        const Polylines& polylines, 
        const FillParams& fill_params
    ) {
        if (polylines.empty()) return;
        
        // 创建挤出实体集合
        ExtrusionEntityCollection* eec = new ExtrusionEntityCollection();
        
        for (const Polyline& polyline : polylines) {
            if (polyline.points.size() < 2) continue;  // 跳过无效路径
            
            // 创建挤出路径
            ExtrusionPath* path = new ExtrusionPath(fill_params.extrusion_role);
            path->polyline = polyline;
            path->mm3_per_mm = fill_params.flow.mm3_per_mm();
            path->width = fill_params.flow.width();
            path->height = fill_params.layer_height;
            
            // 🔧 修复：正确添加ExtrusionPath指针
            eec->entities.emplace_back(path);
        }
        
        // 优化路径顺序
        if (!fill_params.dont_sort && !eec->entities.empty()) {
            eec->chained_path_from(eec->entities.front()->first_point());
        }
        
        // 🔧 修复：正确添加到支撑层
        // 将eec中的实体移动到layer->support_fills中
        layer->support_fills.append(std::move(eec->entities));
        delete eec;  // 清理临时容器
    }
    
    /*!
     * \brief 处理接触面区域的填充
     */
    void process_roof_areas_fill(SupportLayer* layer, const ExPolygons& roof_areas) {
        if (roof_areas.empty() || !layer) return;
        
        // 创建接触面Surface对象
        std::vector<Surface> roof_surfaces = BeltSupportSurfaceGenerator::create_support_surfaces(
            roof_areas, layer->height, stInternal
        );
        
        if (roof_surfaces.empty()) return;
        
        // 创建接触面填充参数
        SupportParameters support_params(*m_object);
        FillParams roof_fill_params = BeltSupportSurfaceGenerator::create_roof_fill_params(support_params);
        
        // 为每个接触面Surface生成填充
        for (const Surface& surface : roof_surfaces) {
            process_single_surface_fill(layer, surface, roof_fill_params);
        }
    }
    
    /*!
     * \brief 批量处理所有层的支撑填充
     */
    void process_all_layers_support_fill() {
        if (m_object->support_layer_count() == 0) return;
        
        BOOST_LOG_TRIVIAL(info) << "Belt Support - Processing advanced infill for " 
                               << m_object->support_layer_count() << " layers";
        
        // 并行处理所有层
        tbb::parallel_for(
            tbb::blocked_range<size_t>(0, m_object->support_layer_count()),
            [this](const tbb::blocked_range<size_t>& range) {
                for (size_t layer_idx = range.begin(); layer_idx < range.end(); ++layer_idx) {
                    SupportLayer* layer = m_object->get_support_layer(layer_idx);
                    if (!layer || layer->base_areas.empty()) continue;
                    
                    // 处理该层的基础支撑填充
                    process_layer_support_fill(layer, layer->base_areas);
                    
                    // 处理接触面填充（如果有）
                    // 注意：roof_areas是protected成员，暂时跳过
                    // if (!layer->roof_areas.empty()) {
                    //     process_roof_areas_fill(layer, layer->roof_areas);
                    // }
                }
            }
        );
        
        BOOST_LOG_TRIVIAL(info) << "Belt Support - Advanced infill processing completed";
    }
    
    /*!
     * \brief 设置填充配置
     */
    void set_fill_config(const BeltSupportFillConfig& config) {
        m_config = config;
    }
    
    /*!
     * \brief 获取当前填充配置
     */
    const BeltSupportFillConfig& get_fill_config() const {
        return m_config;
    }
    
    /*!
     * \brief 🔍 设置调试对象
     */
    void set_debug(BeltSupportDebug* debug) {
        m_debug = debug;
    }
};

} // namespace Slic3r

#endif // BELT_SUPPORT_FILL_PROCESSOR_HPP
