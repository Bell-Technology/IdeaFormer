#include "BeltPrinterHelper.hpp"
#include "Model.hpp"
#include "Geometry.hpp"
#include <boost/log/trivial.hpp>
#include <boost/format.hpp>
#include <cmath>

namespace Slic3r {

// 静态成员定义
std::unordered_map<const ModelVolume*, BeltPrinterHelper::TransformCache> BeltPrinterHelper::s_transform_cache;

Transform3d BeltPrinterHelper::trafo_centered_for_angled_printer_by_volume(
    double gantry_angle, 
    const ModelVolume* pTargetVolume,
    const Transform3d& base_trafo)
{
    if(!pTargetVolume)
    {
        BOOST_LOG_TRIVIAL(warning) << __FUNCTION__ << boost::format(": pTargetVolume is nullptr");
        return Transform3d::Identity();
    }
    
    // Check if transformation is already cached for this volume
    if(has_volume_backup_cache(pTargetVolume, "belt_printer", gantry_angle) && 
       base_trafo.isApprox(get_volume_backup_cache(pTargetVolume, "belt_printer", gantry_angle)))
        return get_volume_transform_cache(pTargetVolume, "belt_printer", gantry_angle);

    set_volume_backup_cache(pTargetVolume, "belt_printer", base_trafo, gantry_angle);
    
    // 定义行优先的 Transform 类型
    // Eigen::Transform<double, 3, Eigen::Affine, Eigen::DontAlign>;
    using Transform3dRowMajor = Eigen::Transform<double, 3, Eigen::Affine, Eigen::RowMajor>;
    Transform3dRowMajor t_row = base_trafo;  // 从列优先转换为行优先
    
    if (std::abs(gantry_angle) > EPSILON) {
        // Create the specific belt printer transformation matrix
        Transform3dRowMajor belt_transform = Transform3dRowMajor::Identity();
        double angle_rad = Geometry::deg2rad(gantry_angle);
        double cos_angle_val = std::cos(angle_rad);
        // Calculate the scaling factor based on gantry angle
        // For 45°: sec(45°) = 1/cos(45°) = √2 ≈ 1.414214
        // For other angles: sec(angle) = 1/cos(angle)
        double sec_angle = 1.0 / cos_angle_val;  // secant of the angle
        // Set the transformation matrix elements with calculated values
        // 正确的45°带式打印机变换矩阵
        belt_transform.matrix() <<
            1.000000,  0.000000,  0.000000,    0.000000,
            0.000000,  0.000000,  sec_angle,   0.000000,
            0.000000, -1.000000,  1.000000,    0.000000,
            0.000000,  0.000000,  0.000000,    1.000000;
        
        BOOST_LOG_TRIVIAL(debug) << "Belt transform matrix:\n" << belt_transform.matrix();
        
        // Apply the belt transformation to the existing transformation
        BOOST_LOG_TRIVIAL(debug) << "Original transform matrix:\n" << t_row.matrix();
        t_row = belt_transform * t_row;
        BOOST_LOG_TRIVIAL(debug) << "Transform matrix after belt transform:\n" << t_row.matrix();

        
        // 转换回列优先进行包围盒计算
        Transform3d t_col = t_row;
        
        // 获取变换后的包围盒
        const TriangleMesh& mesh = pTargetVolume->mesh();
        auto originBBox = mesh.bounding_box();
        auto BBox = mesh.transformed_bounding_box(t_col);
        auto min  = BBox.min;
        auto max  = BBox.max;
        
        BOOST_LOG_TRIVIAL(warning) << "Original BBox: min(" << originBBox.min.x() << ", " << originBBox.min.y() << ", " << originBBox.min.z()
                               << ") max(" << originBBox.max.x() << ", " << originBBox.max.y() << ", " << originBBox.max.z() << ")";
        BOOST_LOG_TRIVIAL(warning) << "Transformed BBox: min(" << min.x() << ", " << min.y() << ", " << min.z()
                               << ") max(" << max.x() << ", " << max.y() << ", " << max.z() << ")";
        
        // 计算需要的偏移量：让变换后的包围盒的Y和Z最小值变成0
        Vec3d offset = Vec3d(0, -min.y(), -min.z());
        
        BOOST_LOG_TRIVIAL(warning) << "Calculated offset: (" << offset.x() << ", " << offset.y() << ", " << offset.z() << ")";
        
        // 创建平移变换矩阵并应用偏移
        Transform3dRowMajor offset_transform = Transform3dRowMajor::Identity();
        offset_transform.translation() = offset;
        t_row = offset_transform * t_row;

        BOOST_LOG_TRIVIAL(warning) << "Transform matrix after offset:\n" << t_row.matrix();
        
        // 转换回列优先进行最终验证
        Transform3d t_final = t_row;
        auto final_bbox = mesh.transformed_bounding_box(t_final);
        BOOST_LOG_TRIVIAL(warning) << "Final BBox: min(" << final_bbox.min.x() << ", " << final_bbox.min.y() << ", " << final_bbox.min.z()
                               << ") max(" << final_bbox.max.x() << ", " << final_bbox.max.y() << ", " << final_bbox.max.z() << ")";
        
    } else {
        BOOST_LOG_TRIVIAL(warning) << __FUNCTION__ << boost::format(": No belt transformation needed, gantry_angle=%1%°") % gantry_angle;
    }
    
    // 转换回列优先的 Transform3d 返回
    Transform3d t = t_row;
    set_volume_transform_cache(pTargetVolume, "belt_printer", t, gantry_angle);
    return t;
}

bool BeltPrinterHelper::needs_belt_transformation(double gantry_angle)
{
    return std::abs(gantry_angle) > EPSILON;
}

SlicingParameters BeltPrinterHelper::get_belt_slicing_parameters(
    const SlicingParameters& original_params,
    double gantry_angle,
    const ModelObject* model_object)
{
    // 创建副本以避免修改原始参数
    SlicingParameters belt_params = original_params;
    
    if (needs_belt_transformation(gantry_angle)) {
        double angle_rad = Geometry::deg2rad(gantry_angle);
        double cos_angle_val = std::cos(angle_rad);
        double sec_angle = 1.0 / cos_angle_val;  // secant of the angle
        
        BOOST_LOG_TRIVIAL(info) << "Adjusting slicing parameters for belt printer, gantry angle: " << gantry_angle << "°";
        BOOST_LOG_TRIVIAL(debug) << "Original layer height: " << original_params.layer_height;
        
        // 计算变换后的实际包围盒高度
        coordf_t transformed_object_height = 0.0;
        if (model_object && !model_object->volumes.empty()) {
            // 使用第一个ModelVolume计算变换后的包围盒
            const ModelVolume* first_volume = model_object->volumes.front();
            if (first_volume) {
                // 应用带式打印机变换矩阵
                Transform3d belt_trafo = trafo_centered_for_angled_printer_by_volume(
                    gantry_angle, first_volume, Transform3d::Identity());
                
                // 计算变换后的包围盒
                auto transformed_bbox = first_volume->mesh().transformed_bounding_box(belt_trafo);
                transformed_object_height = transformed_bbox.size().z();
                
                BOOST_LOG_TRIVIAL(debug) << "Original object height: " << model_object->raw_mesh_bounding_box().size().z();
                BOOST_LOG_TRIVIAL(debug) << "Transformed object height: " << transformed_object_height;
            }
        }
        
        // 如果计算失败，使用数学公式作为后备
        if (transformed_object_height <= 0.0) {
            coordf_t original_height = model_object ? model_object->raw_mesh_bounding_box().size().z() : 0.0;
            transformed_object_height = original_height * sec_angle;
            BOOST_LOG_TRIVIAL(warning) << "Using mathematical fallback for object height calculation";
        }
        
        // 调整层高：层高需要按照角度比率调整
        // 对于45°角度，实际层高需要乘以 sec(45°) ≈ 1.414 来补偿倾斜角度
        belt_params.layer_height = original_params.layer_height * sec_angle;
        
        // 调整首层打印高度
        belt_params.first_print_layer_height = original_params.first_print_layer_height * sec_angle;
        
        // 调整首个对象层高度
        belt_params.first_object_layer_height = original_params.first_object_layer_height * sec_angle;
        
        // 使用变换后的实际包围盒高度设置Z坐标最大值
        belt_params.object_print_z_max = original_params.object_print_z_min + transformed_object_height;
        belt_params.object_print_z_uncompensated_max = original_params.object_print_z_min + transformed_object_height;
        
        // 如果有raft，也需要调整raft层的高度
        if (belt_params.raft_layers() > 0) {
            belt_params.base_raft_layer_height *= sec_angle;
            belt_params.interface_raft_layer_height *= sec_angle;
            belt_params.contact_raft_layer_height *= sec_angle;
            
            // 更新raft相关的Z坐标
            belt_params.raft_base_top_z *= sec_angle;
            belt_params.raft_interface_top_z *= sec_angle;
            belt_params.raft_contact_top_z *= sec_angle;
        }
        
        // 调整最小/最大层高限制
        belt_params.min_layer_height *= sec_angle;
        belt_params.max_layer_height *= sec_angle;
        belt_params.max_suport_layer_height *= sec_angle;
        
        BOOST_LOG_TRIVIAL(info) << "Adjusted layer height: " << belt_params.layer_height;
        BOOST_LOG_TRIVIAL(info) << "Adjusted object print Z max: " << belt_params.object_print_z_max;
        BOOST_LOG_TRIVIAL(info) << "Angle correction factor (cos): " << cos_angle_val;
        BOOST_LOG_TRIVIAL(info) << "Height scaling factor (sec): " << sec_angle;
    }
    
    return belt_params;
}

// 缓存相关的私有方法实现
bool BeltPrinterHelper::has_volume_backup_cache(const ModelVolume* volume, const std::string& key, double gantry_angle)
{
    auto it = s_transform_cache.find(volume);
    if (it == s_transform_cache.end()) {
        return false;
    }
    
    const TransformCache& cache = it->second;
    return (cache.key == key && std::abs(cache.gantry_angle - gantry_angle) < EPSILON);
}

Transform3d BeltPrinterHelper::get_volume_backup_cache(const ModelVolume* volume, const std::string& key, double gantry_angle)
{
    auto it = s_transform_cache.find(volume);
    if (it != s_transform_cache.end() && 
        it->second.key == key && 
        std::abs(it->second.gantry_angle - gantry_angle) < EPSILON) {
        return it->second.backup_trafo;
    }
    return Transform3d::Identity();
}

void BeltPrinterHelper::set_volume_backup_cache(const ModelVolume* volume, const std::string& key, const Transform3d& trafo, double gantry_angle)
{
    TransformCache& cache = s_transform_cache[volume];
    cache.backup_trafo = trafo;
    cache.key = key;
    cache.gantry_angle = gantry_angle;
}

Transform3d BeltPrinterHelper::get_volume_transform_cache(const ModelVolume* volume, const std::string& key, double gantry_angle)
{
    auto it = s_transform_cache.find(volume);
    if (it != s_transform_cache.end() && 
        it->second.key == key && 
        std::abs(it->second.gantry_angle - gantry_angle) < EPSILON) {
        return it->second.result_trafo;
    }
    return Transform3d::Identity();
}

void BeltPrinterHelper::set_volume_transform_cache(const ModelVolume* volume, const std::string& key, const Transform3d& trafo, double gantry_angle)
{
    TransformCache& cache = s_transform_cache[volume];
    cache.result_trafo = trafo;
    cache.key = key;
    cache.gantry_angle = gantry_angle;
}

} // namespace Slic3r