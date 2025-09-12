#ifndef slic3r_BeltPrintPerimeterGenerator_hpp_
#define slic3r_BeltPrintPerimeterGenerator_hpp_

// #include "libslic3r.h"
#include "PerimeterGenerator.hpp"
// #include <vector>
// #include "Layer.hpp"
// #include "Flow.hpp"
// #include "Polygon.hpp"
// #include "PrintConfig.hpp"
// #include "SurfaceCollection.hpp"


namespace Slic3r {

// 假设 PerimeterGenerator 已经有 virtual ~PerimeterGenerator()
class BeltPrintPerimeterGenerator : public PerimeterGenerator {
public:
    // 构造函数：直接转发参数给基类构造函数
    BeltPrintPerimeterGenerator(
        const SurfaceCollection*    slices,
        const LayerRegionPtrs*      compatible_regions,
        double                      layer_height,
        coordf_t                    slice_z,
        Flow                        flow,
        const PrintRegionConfig*    config,
        const PrintObjectConfig*    object_config,
        const PrintConfig*          print_config,
        const bool                  spiral_mode,
        ExtrusionEntityCollection*  loops,
        ExtrusionEntityCollection*  gap_fill,
        SurfaceCollection*          fill_surfaces,
        ExPolygons*                 fill_no_overlap
    )
    : PerimeterGenerator(slices,
                         compatible_regions,
                         layer_height,
                         slice_z,
                         flow,
                         config,
                         object_config,
                         print_config,
                         spiral_mode,
                         loops,
                         gap_fill,
                         fill_surfaces,
                         fill_no_overlap)
    {
        // 这里可以加皮带机特有的初始化逻辑
    }

    // 虚析构，保证多态删除安全
    ~BeltPrintPerimeterGenerator() override = default;
    // void isIdeaformer();
    void split_top_surfaces(const ExPolygons &orig_polygons, ExPolygons &top_fills,
                                            ExPolygons &non_top_polygons, ExPolygons &fill_clip) const override;
    void apply_extra_perimeters(ExPolygons &infill_area)override;
    void process_classic()override;
    void add_infill_contour_for_arachne(ExPolygons        infill_contour,
                                        int                loops,
                                        coord_t            ext_perimeter_spacing,
                                        coord_t            perimeter_spacing,
                                        coord_t            min_perimeter_infill_spacing,
                                        coord_t            spacing,
                                        bool               is_inner_part)override;
    void process_no_bridge(Surfaces& all_surfaces, coord_t perimeter_spacing, coord_t ext_perimeter_width)override;
    void process_arachne()override;
    std::vector<Polygons> generate_lower_polygons_series(float width)override;

private:
    // 派生类自己的成员变量
};
}

#endif