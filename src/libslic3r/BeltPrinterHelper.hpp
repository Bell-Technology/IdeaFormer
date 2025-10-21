#ifndef slic3r_BeltPrinterHelper_hpp_
#define slic3r_BeltPrinterHelper_hpp_

#include "libslic3r.h"
#include "Point.hpp"
#include "Geometry.hpp"
#include "TriangleMesh.hpp"
#include "Model.hpp"
#include "Slicing.hpp"
#include <Eigen/Dense>
#include <unordered_map>
#include <string>

namespace Slic3r {

class ModelVolume;
class PrintObject;

// 🔧 结构化的三维brim区域数据结构
struct BrimRegion3D {
    ObjectID object_id;
    size_t region_index;
    bool is_support_brim;
    std::vector<Vec3d> contour_points;
    std::vector<std::vector<Vec3d>> hole_points;
    Point original_2d_bbox_center;  // 🔧 原始 2D brim 的包围盒中心（用于对齐）
    
    BrimRegion3D(ObjectID id, size_t idx, bool is_support = false) 
        : object_id(id), region_index(idx), is_support_brim(is_support), original_2d_bbox_center(Point(0, 0)) {}
};

class BeltPrinterHelper
{
public:
    BeltPrinterHelper() = default;
    ~BeltPrinterHelper() = default;

    // 为带式打印机计算居中变换矩阵 - 严格按照原始实现
    static Transform3d trafo_centered_for_angled_printer_by_volume(
        double gantry_angle, 
        const ModelVolume* pTargetVolume,
        const Transform3d& base_trafo
    );

    // 检查是否需要带式打印机变换
    static bool needs_belt_transformation(double gantry_angle);

    // 创建带式打印机变换矩阵
    static Transform3d create_belt_transform_matrix(double gantry_angle);

    // 获取针对带式打印机调整的切片参数
    static SlicingParameters get_belt_slicing_parameters(
        const SlicingParameters& original_params,
        double gantry_angle,
        const ModelObject* model_object
    );

    // 🆕 获取原始底层轮廓用于brim计算（不应用45°打印机变换）
    static ExPolygons get_original_bottom_layer_contours(
        const PrintObject* print_object, 
        double gantry_angle
    );



    // 🆕 为带式打印机生成和处理brim数据
    static void generate_belt_printer_brim(
        const std::map<ObjectID, ExPolygons>& brimAreaMap,
        const std::map<ObjectID, ExPolygons>& supportBrimAreaMap,
        const Print& print
    );

    // 🆕 为每层生成垂直brim填充线段
    static void generate_vertical_brim_for_layers(
        const std::vector<BrimRegion3D>& transformed_brim_regions,
        PrintObject* print_object
    );

private:
    // 缓存相关的静态方法和数据
    struct TransformCache {
        Transform3d backup_trafo;
        Transform3d result_trafo;
        BoundingBoxf3 result_bbox;  // 缓存变形后的包围盒
        double gantry_angle;
        std::string key;
    };

    static std::unordered_map<const ModelVolume*, TransformCache> s_transform_cache;

    static bool has_volume_backup_cache(const ModelVolume* volume, const std::string& key, double gantry_angle);
    static Transform3d get_volume_backup_cache(const ModelVolume* volume, const std::string& key, double gantry_angle);
    static void set_volume_backup_cache(const ModelVolume* volume, const std::string& key, const Transform3d& trafo, double gantry_angle);
    static Transform3d get_volume_transform_cache(const ModelVolume* volume, const std::string& key, double gantry_angle);
    static void set_volume_transform_cache(const ModelVolume* volume, const std::string& key, const Transform3d& trafo, double gantry_angle);
    static void set_volume_bbox_cache(const ModelVolume* volume, const std::string& key, const BoundingBoxf3& bbox, double gantry_angle);

public:
    // 获取缓存的变形后包围盒
    static BoundingBoxf3 get_volume_transformed_bbox(const ModelVolume* volume, const std::string& key, double gantry_angle);
    static bool has_volume_transformed_bbox(const ModelVolume* volume, const std::string& key, double gantry_angle);

    // Flow calculation helpers for belt printers
    
    /// @brief Calculate actual layer thickness from adjusted layer height for belt printers
    /// @param adjusted_layer_height The layer height adjusted for Z-axis movement (scaled by sec(angle))
    /// @param gantry_angle The gantry angle in degrees (typically 45° for belt printers)
    /// @return The actual printed layer thickness for flow calculation (adjusted_height * cos(angle))
    /// @note For 45° belt printers: Z movement is scaled by 1.414, but flow should use original thickness
    static float calculate_actual_layer_thickness(float adjusted_layer_height, double gantry_angle);
    
    /// @brief Check if flow correction is needed and safe to apply
    /// @param gantry_angle The gantry angle in degrees
    /// @return true if angle is valid and requires belt printer flow correction
    static bool should_apply_flow_correction(double gantry_angle);

private:
};

} // namespace Slic3r

#endif // slic3r_BeltPrinterHelper_hpp_
