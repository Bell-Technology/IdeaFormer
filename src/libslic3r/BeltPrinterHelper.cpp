#include "BeltPrinterHelper.hpp"
#include "Model.hpp"
#include "Geometry.hpp"
#include "Print.hpp"
#include "TriangleMeshSlicer.hpp"
#include "Layer.hpp"
#include "SVG.hpp"
#include "ExtrusionEntity.hpp"
#include <boost/log/trivial.hpp>
#include <boost/format.hpp>
#include <cmath>
#include <fstream>
#include <iomanip>

namespace Slic3r {

// 静态成员定义
std::unordered_map<const ModelVolume*, BeltPrinterHelper::TransformCache> BeltPrinterHelper::s_transform_cache;

// 辅助函数：保存ExPolygons轮廓到文本文件
static void save_expolygons_to_txt(const ExPolygons& contours, const std::string& filename, const std::string& description) {
    try {
        std::ofstream file(filename);
        if (!file.is_open()) {
            BOOST_LOG_TRIVIAL(error) << "Failed to open file for writing: " << filename;
            return;
        }
        
        file << std::fixed << std::setprecision(6);
        file << "# " << description << "\n";
        file << "# Format: ExPolygon_Index Contour_Type Point_Index X Y\n";
        file << "# Contour_Type: 0=outer, 1=hole\n";
        file << "# Coordinates are in mm units\n\n";
        
        for (size_t expoly_idx = 0; expoly_idx < contours.size(); ++expoly_idx) {
            const ExPolygon& expoly = contours[expoly_idx];
            
            // 保存外轮廓
            file << "# ExPolygon " << expoly_idx << " - Outer contour (" 
                 << expoly.contour.points.size() << " points)\n";
            for (size_t pt_idx = 0; pt_idx < expoly.contour.points.size(); ++pt_idx) {
                const Point& pt = expoly.contour.points[pt_idx];
                file << expoly_idx << " 0 " << pt_idx << " " 
                     << unscale<double>(pt.x()) << " " << unscale<double>(pt.y()) << "\n";
            }
            
            // 保存孔洞
            for (size_t hole_idx = 0; hole_idx < expoly.holes.size(); ++hole_idx) {
                const Polygon& hole = expoly.holes[hole_idx];
                file << "# ExPolygon " << expoly_idx << " - Hole " << hole_idx 
                     << " (" << hole.points.size() << " points)\n";
                for (size_t pt_idx = 0; pt_idx < hole.points.size(); ++pt_idx) {
                    const Point& pt = hole.points[pt_idx];
                    file << expoly_idx << " " << (hole_idx + 1) << " " << pt_idx << " " 
                         << unscale<double>(pt.x()) << " " << unscale<double>(pt.y()) << "\n";
                }
            }
            file << "\n";
        }
        
        file.close();
        BOOST_LOG_TRIVIAL(info) << "Successfully saved " << contours.size() 
                               << " contours to file: " << filename;
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "Error saving contours to file: " << e.what();
    }
}

// 辅助函数：保存ExPolygons轮廓到SVG文件
static void save_expolygons_to_svg(const ExPolygons& contours, const std::string& filename, const std::string& description) {
    try {
        BoundingBox bbox;
        for (const auto& expoly : contours) {
            bbox.merge(get_extents(expoly));
        }
        
        if (!bbox.defined) {
            BOOST_LOG_TRIVIAL(warning) << "No contours found for SVG visualization: " << filename;
            return;
        }
        
        SVG svg(filename, bbox);
        svg.draw(contours, "blue", 0.1);
        svg.Close();
        
        BOOST_LOG_TRIVIAL(info) << "Successfully saved contours visualization to: " << filename;
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(warning) << "Failed to save SVG visualization: " << e.what();
    }
}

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

ExPolygons BeltPrinterHelper::get_original_bottom_layer_contours(
    const PrintObject* print_object, double gantry_angle)
{
    BOOST_LOG_TRIVIAL(info) << "🏗️ Getting ORIGINAL bottom layer contours (without belt transformation) for brim calculation";
    
    ExPolygons contours;
    
    if (!print_object || !print_object->model_object()) {
        BOOST_LOG_TRIVIAL(warning) << "Invalid print_object or model_object";
        return contours;
    }
    
    const ModelObject* model_object = print_object->model_object();
    
    // 获取原始模型的mesh数据
    TriangleMesh raw_mesh = model_object->raw_mesh();
    if (raw_mesh.empty()) {
        BOOST_LOG_TRIVIAL(warning) << "Model object has empty mesh";
        return contours;
    }
    
    BOOST_LOG_TRIVIAL(debug) << "Raw mesh vertices: " << raw_mesh.its.vertices.size() 
                            << ", faces: " << raw_mesh.facets_count();
    
    // 🔧 修复：获取PrintObject的原始变换矩阵，但需要考虑PrintInstance的位置
    // 注意：PrintObject可能有多个实例，每个实例都有自己的位置偏移
    Transform3d object_trafo = print_object->trafo_centered();
    
    BOOST_LOG_TRIVIAL(debug) << "Base object transformation matrix (without belt transformation):\n" << object_trafo.matrix();
    BOOST_LOG_TRIVIAL(debug) << "PrintObject has " << print_object->instances().size() << " instances";
    
    // 注意：这里故意不应用45°打印机变换，因为我们要获取原始的底层轮廓
    
    // 设置切片参数
    MeshSlicingParamsEx slicing_params;
    slicing_params.trafo = object_trafo;
    slicing_params.mode = MeshSlicingParams::SlicingMode::Regular;
    slicing_params.closing_radius = 0.049f; // 默认的闭合半径
    
    // 获取第一层的Z高度
    // 对于底层轮廓，我们使用一个很小的Z值来确保捕获底部
    float first_layer_z = 0.01f; // 1mm的很小高度来捕获底层
    
    // 如果有层高信息，使用实际的第一层高度
    if (!print_object->layers().empty()) {
        const Layer* first_layer = print_object->layers().front();
        first_layer_z = static_cast<float>(first_layer->slice_z);
        BOOST_LOG_TRIVIAL(debug) << "Using actual first layer Z: " << first_layer_z;
    }
    
    try {
        // 对mesh进行切片，获取第一层的轮廓
        std::vector<float> zs = { first_layer_z };
        std::vector<ExPolygons> sliced_layers = slice_mesh_ex(
            raw_mesh.its, zs, slicing_params);
        
        if (!sliced_layers.empty() && !sliced_layers[0].empty()) {
            ExPolygons base_contours = std::move(sliced_layers[0]);
            
            // 🔧 暂时屏蔽实例位置偏移处理，直接使用原始轮廓
        /*
        // 🔧 修复：为每个PrintInstance应用位置变换，生成实际打印床位置的轮廓
            for (const PrintInstance& instance : print_object->instances()) {
                Point instance_shift = instance.shift_without_plate_offset();
                BOOST_LOG_TRIVIAL(debug) << "Applying instance shift: (" 
                                        << unscale<double>(instance_shift.x()) << ", " 
                                        << unscale<double>(instance_shift.y()) << ")";
                
                // 复制基础轮廓并应用实例位置偏移
                for (const ExPolygon& base_expoly : base_contours) {
                    ExPolygon transformed_expoly = base_expoly;
                    transformed_expoly.translate(instance_shift);
                    contours.emplace_back(std::move(transformed_expoly));
                }
            }
        */
        
        // 🔧 暂时直接使用基础轮廓，不应用实例偏移
        contours = base_contours;
        BOOST_LOG_TRIVIAL(debug) << "Using base contours without instance offset";
            
            BOOST_LOG_TRIVIAL(info) << "Successfully extracted " << contours.size() 
                                   << " bottom layer contours (including all instances)";
            
            // 输出轮廓信息用于调试
            for (size_t i = 0; i < contours.size(); ++i) {
                const ExPolygon& expoly = contours[i];
                BOOST_LOG_TRIVIAL(debug) << "Contour " << i << ": outer points=" 
                                        << expoly.contour.points.size()
                                        << ", holes=" << expoly.holes.size();
            }
            
            // 保存轮廓到文件
            std::string base_filename = "original_bottom_layer_contours";
            std::string description = "Original Bottom Layer Contours";
            
            if (model_object && !model_object->name.empty()) {
                // 使用模型名称作为文件名的一部分
                base_filename = model_object->name + "_original_bottom_contours";
                description = model_object->name + " - Original Bottom Layer Contours";
            }
            
            // 使用通用保存函数
            // save_geometry_to_file(contours, base_filename, description);
            
        } else {
            BOOST_LOG_TRIVIAL(warning) << "No contours found at first layer Z=" << first_layer_z;
        }
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "Error during mesh slicing: " << e.what();
    }
    
    return contours;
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

// 通用保存函数重载：保存ExPolygons轮廓数据
void BeltPrinterHelper::save_geometry_to_file(
    const ExPolygons& contours,
    const std::string& base_filename,
    const std::string& description)
{
    BOOST_LOG_TRIVIAL(info) << "🏗️ Saving geometry data: " << description;
    
    if (contours.empty()) {
        BOOST_LOG_TRIVIAL(warning) << "No contours to save for: " << description;
        return;
    }
    
    // 保存为文本格式
    std::string txt_filename = base_filename + ".txt";
    save_expolygons_to_txt(contours, txt_filename, description);
    
    // 保存为SVG格式（可视化）
    std::string svg_filename = base_filename + ".svg";
    save_expolygons_to_svg(contours, svg_filename, description);
}

// 通用保存函数重载：保存brim挤出数据
void BeltPrinterHelper::save_geometry_to_file(
    const std::map<ObjectID, ExtrusionEntityCollection>& brimMap,
    const std::map<ObjectID, ExtrusionEntityCollection>& supportBrimMap,
    const Print& print,
    const std::string& base_filename,
    const std::string& description)
{
    BOOST_LOG_TRIVIAL(info) << "🏗️ Saving geometry data: " << description;
    BOOST_LOG_TRIVIAL(info) << "  - brimMap.size() = " << brimMap.size();
    BOOST_LOG_TRIVIAL(info) << "  - supportBrimMap.size() = " << supportBrimMap.size();
    
    try {
        // 保存主要的brim数据
        if (!brimMap.empty()) {
            std::string brim_filename = base_filename + "_brim_data.txt";
            std::ofstream brim_file(brim_filename);
            if (brim_file.is_open()) {
                brim_file << std::fixed << std::setprecision(6);
                brim_file << "# " << description << " - Brim Data\n";
                brim_file << "# Format: ObjectID ExtrusionType PathIndex PointIndex X Y Width Height\n";
                brim_file << "# ExtrusionType: 0=perimeter, 1=external_perimeter, 2=overhang_perimeter, 3=internal_infill, etc.\n\n";
                
                for (const auto& [object_id, brim_collection] : brimMap) {
                    const PrintObject* print_object = print.get_object(object_id);
                    std::string object_name = print_object && print_object->model_object() ? 
                                            print_object->model_object()->name : "unknown";
                    
                    brim_file << "# Object: " << object_name << " (ID: " << object_id.id << ")\n";
                    
                    size_t path_index = 0;
                    for (const ExtrusionEntity* entity : brim_collection.entities) {
                        if (const ExtrusionPath* path = dynamic_cast<const ExtrusionPath*>(entity)) {
                            brim_file << "# Path " << path_index << " - " << path->polyline.points.size() << " points\n";
                            
                            for (size_t pt_idx = 0; pt_idx < path->polyline.points.size(); ++pt_idx) {
                                const Point& pt = path->polyline.points[pt_idx];
                                brim_file << object_id.id << " " << static_cast<int>(path->role()) << " " 
                                         << path_index << " " << pt_idx << " "
                                         << unscale<double>(pt.x()) << " " << unscale<double>(pt.y()) << " "
                                         << path->width << " " << path->height << "\n";
                            }
                            path_index++;
                        } else if (const ExtrusionLoop* loop = dynamic_cast<const ExtrusionLoop*>(entity)) {
                            brim_file << "# Loop " << path_index << " - " << loop->paths.size() << " paths\n";
                            
                            for (const ExtrusionPath& loop_path : loop->paths) {
                                for (size_t pt_idx = 0; pt_idx < loop_path.polyline.points.size(); ++pt_idx) {
                                    const Point& pt = loop_path.polyline.points[pt_idx];
                                    brim_file << object_id.id << " " << static_cast<int>(loop_path.role()) << " " 
                                             << path_index << " " << pt_idx << " "
                                             << unscale<double>(pt.x()) << " " << unscale<double>(pt.y()) << " "
                                             << loop_path.width << " " << loop_path.height << "\n";
                                }
                            }
                            path_index++;
                        }
                    }
                    brim_file << "\n";
                }
                
                brim_file.close();
                BOOST_LOG_TRIVIAL(info) << "Successfully saved brim data to: " << brim_filename;
            } else {
                BOOST_LOG_TRIVIAL(error) << "Failed to open brim file for writing: " << brim_filename;
            }
        }
        
        // 保存支撑brim数据
        if (!supportBrimMap.empty()) {
            std::string support_brim_filename = base_filename + "_support_brim_data.txt";
            std::ofstream support_file(support_brim_filename);
            if (support_file.is_open()) {
                support_file << std::fixed << std::setprecision(6);
                support_file << "# Generated Support Brim Data\n";
                support_file << "# Format: ObjectID ExtrusionType PathIndex PointIndex X Y Width Height\n\n";
                
                for (const auto& [object_id, support_brim_collection] : supportBrimMap) {
                    const PrintObject* print_object = print.get_object(object_id);
                    std::string object_name = print_object && print_object->model_object() ? 
                                            print_object->model_object()->name : "unknown";
                    
                    support_file << "# Support Object: " << object_name << " (ID: " << object_id.id << ")\n";
                    
                    size_t path_index = 0;
                    for (const ExtrusionEntity* entity : support_brim_collection.entities) {
                        if (const ExtrusionPath* path = dynamic_cast<const ExtrusionPath*>(entity)) {
                            for (size_t pt_idx = 0; pt_idx < path->polyline.points.size(); ++pt_idx) {
                                const Point& pt = path->polyline.points[pt_idx];
                                support_file << object_id.id << " " << static_cast<int>(path->role()) << " " 
                                           << path_index << " " << pt_idx << " "
                                           << unscale<double>(pt.x()) << " " << unscale<double>(pt.y()) << " "
                                           << path->width << " " << path->height << "\n";
                            }
                            path_index++;
                        }
                    }
                    support_file << "\n";
                }
                
                support_file.close();
                BOOST_LOG_TRIVIAL(info) << "Successfully saved support brim data to: " << support_brim_filename;
            } else {
                BOOST_LOG_TRIVIAL(error) << "Failed to open support brim file for writing: " << support_brim_filename;
            }
        }
        
        // 创建SVG可视化
        try {
            std::string svg_filename = base_filename + "_brim_visualization.svg";
            BoundingBox bbox;
            
            // 计算所有brim的边界框
            for (const auto& [object_id, brim_collection] : brimMap) {
                for (const ExtrusionEntity* entity : brim_collection.entities) {
                    if (const ExtrusionPath* path = dynamic_cast<const ExtrusionPath*>(entity)) {
                        bbox.merge(get_extents(path->polyline));
                    } else if (const ExtrusionLoop* loop = dynamic_cast<const ExtrusionLoop*>(entity)) {
                        for (const ExtrusionPath& loop_path : loop->paths) {
                            bbox.merge(get_extents(loop_path.polyline));
                        }
                    }
                }
            }
            for (const auto& [object_id, support_brim_collection] : supportBrimMap) {
                for (const ExtrusionEntity* entity : support_brim_collection.entities) {
                    if (const ExtrusionPath* path = dynamic_cast<const ExtrusionPath*>(entity)) {
                        bbox.merge(get_extents(path->polyline));
                    } else if (const ExtrusionLoop* loop = dynamic_cast<const ExtrusionLoop*>(entity)) {
                        for (const ExtrusionPath& loop_path : loop->paths) {
                            bbox.merge(get_extents(loop_path.polyline));
                        }
                    }
                }
            }
            
            if (!bbox.defined) {
                BOOST_LOG_TRIVIAL(warning) << "No brim data found for SVG visualization";
                return;
            }
            
            SVG svg(svg_filename, bbox);
            
            // 绘制主要brim（蓝色）
            for (const auto& [object_id, brim_collection] : brimMap) {
                for (const ExtrusionEntity* entity : brim_collection.entities) {
                    if (const ExtrusionPath* path = dynamic_cast<const ExtrusionPath*>(entity)) {
                        svg.draw(path->polyline, "blue", unscale<double>(path->width));
                    } else if (const ExtrusionLoop* loop = dynamic_cast<const ExtrusionLoop*>(entity)) {
                        for (const ExtrusionPath& loop_path : loop->paths) {
                            svg.draw(loop_path.polyline, "blue", unscale<double>(loop_path.width));
                        }
                    }
                }
            }
            
            // 绘制支撑brim（红色）
            for (const auto& [object_id, support_brim_collection] : supportBrimMap) {
                for (const ExtrusionEntity* entity : support_brim_collection.entities) {
                    if (const ExtrusionPath* path = dynamic_cast<const ExtrusionPath*>(entity)) {
                        svg.draw(path->polyline, "red", unscale<double>(path->width));
                    }
                }
            }
            
            svg.Close();
            BOOST_LOG_TRIVIAL(info) << "Successfully saved brim visualization to: " << svg_filename;
            
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(warning) << "Failed to save brim SVG visualization: " << e.what();
        }
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "Error saving brim data: " << e.what();
    }
}

// 向后兼容的brim保存函数
void BeltPrinterHelper::save_brim_to_file(
    const std::map<ObjectID, ExtrusionEntityCollection>& brimMap,
    const std::map<ObjectID, ExtrusionEntityCollection>& supportBrimMap,
    const Print& print)
{
    // save_geometry_to_file(brimMap, supportBrimMap, print, "generated_brim", "Generated Brim Data");
}

// 🔧 改进的数据结构：BrimRegion3D现在在头文件中定义

// 辅助函数：将ExPolygons转换为结构化的三维brim区域
static std::vector<BrimRegion3D> convert_expolygons_to_structured_3d(
    const std::map<ObjectID, ExPolygons>& brimAreaMap, 
    const std::map<ObjectID, ExPolygons>& supportBrimAreaMap,
    double z_value = 0.0) {
    
    std::vector<BrimRegion3D> brim_regions;
    
    // 处理对象brim区域
    for (const auto& [objectId, brimAreas] : brimAreaMap) {
        for (size_t region_idx = 0; region_idx < brimAreas.size(); ++region_idx) {
            const ExPolygon& expoly = brimAreas[region_idx];
            
            BrimRegion3D region(objectId, region_idx, false);
            
            // 转换外轮廓
            for (const Point& pt : expoly.contour.points) {
                region.contour_points.emplace_back(
                    unscale<double>(pt.x()), 
                    unscale<double>(pt.y()), 
                    z_value
                );
            }
            
            // 转换孔洞
            region.hole_points.reserve(expoly.holes.size());
            for (const Polygon& hole : expoly.holes) {
                std::vector<Vec3d> hole_3d;
                for (const Point& pt : hole.points) {
                    hole_3d.emplace_back(
                        unscale<double>(pt.x()), 
                        unscale<double>(pt.y()), 
                        z_value
                    );
                }
                region.hole_points.push_back(std::move(hole_3d));
            }
            
            brim_regions.push_back(std::move(region));
        }
    }
    
    // 处理支撑brim区域
    for (const auto& [objectId, supportBrimAreas] : supportBrimAreaMap) {
        for (size_t region_idx = 0; region_idx < supportBrimAreas.size(); ++region_idx) {
            const ExPolygon& expoly = supportBrimAreas[region_idx];
            
            BrimRegion3D region(objectId, region_idx, true);
            
            // 转换外轮廓
            for (const Point& pt : expoly.contour.points) {
                region.contour_points.emplace_back(
                    unscale<double>(pt.x()), 
                    unscale<double>(pt.y()), 
                    z_value
                );
            }
            
            // 转换孔洞
            region.hole_points.reserve(expoly.holes.size());
            for (const Polygon& hole : expoly.holes) {
                std::vector<Vec3d> hole_3d;
                for (const Point& pt : hole.points) {
                    hole_3d.emplace_back(
                        unscale<double>(pt.x()), 
                        unscale<double>(pt.y()), 
                        z_value
                    );
                }
                region.hole_points.push_back(std::move(hole_3d));
            }
            
            brim_regions.push_back(std::move(region));
        }
    }
    
    return brim_regions;
}

// 辅助函数：将ExPolygons转换为三维点集合（z=0）- 保留用于兼容
static std::vector<Vec3d> convert_expolygons_to_3d(const ExPolygons& expolygons, double z_value = 0.0) {
    std::vector<Vec3d> points_3d;
    
    for (const ExPolygon& expoly : expolygons) {
        // 处理外轮廓
        for (const Point& pt : expoly.contour.points) {
            points_3d.emplace_back(unscale<double>(pt.x()), unscale<double>(pt.y()), z_value);
        }
        
        // 处理孔洞
        for (const Polygon& hole : expoly.holes) {
            for (const Point& pt : hole.points) {
                points_3d.emplace_back(unscale<double>(pt.x()), unscale<double>(pt.y()), z_value);
            }
        }
    }
    
    return points_3d;
}

// 辅助函数：保存三维点数据到文件
static void save_3d_points_to_file(const std::vector<Vec3d>& points, const std::string& filename, const std::string& description) {
    try {
        std::ofstream file(filename);
        if (!file.is_open()) {
            BOOST_LOG_TRIVIAL(error) << "Failed to open file for writing: " << filename;
            return;
        }
        
        file << std::fixed << std::setprecision(6);
        file << "# " << description << "\n";
        file << "# Format: Point_Index X Y Z\n";
        file << "# Coordinates are in mm units\n\n";
        
        for (size_t i = 0; i < points.size(); ++i) {
            const Vec3d& pt = points[i];
            file << i << " " << pt.x() << " " << pt.y() << " " << pt.z() << "\n";
        }
        
        file.close();
        BOOST_LOG_TRIVIAL(info) << "Successfully saved " << points.size() 
                               << " 3D points to file: " << filename;
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "Error saving 3D points to file: " << e.what();
    }
}

// 辅助函数：计算点集合的中心点
static Vec3d calculate_centroid(const std::vector<Vec3d>& points) {
    if (points.empty()) {
        return Vec3d::Zero();
    }
    
    Vec3d centroid = Vec3d::Zero();
    for (const Vec3d& pt : points) {
        centroid += pt;
    }
    centroid /= double(points.size());
    
    return centroid;
}

// 辅助函数：将点集合中心化到原点
static std::vector<Vec3d> center_points_to_origin(const std::vector<Vec3d>& points, Vec3d& centroid_out) {
    centroid_out = calculate_centroid(points);
    
    std::vector<Vec3d> centered_points;
    centered_points.reserve(points.size());
    
    for (const Vec3d& pt : points) {
        centered_points.push_back(pt - centroid_out);
    }
    
    BOOST_LOG_TRIVIAL(debug) << "Brim centroid: (" << centroid_out.x() << ", " << centroid_out.y() << ", " << centroid_out.z() << ")";
    
    return centered_points;
}

// 辅助函数：将中心化后的点集合恢复到原始位置
static std::vector<Vec3d> restore_points_from_origin(const std::vector<Vec3d>& centered_points, const Vec3d& original_centroid) {
    std::vector<Vec3d> restored_points;
    restored_points.reserve(centered_points.size());
    
    for (const Vec3d& pt : centered_points) {
        restored_points.push_back(pt + original_centroid);
    }
    
    return restored_points;
}

// 辅助函数：应用变换矩阵到三维点集合（带中心化处理）
static std::vector<Vec3d> apply_transform_to_points_with_centering(const std::vector<Vec3d>& points, const Transform3d& transform) {
    if (points.empty()) {
        return points;
    }
    
    // 第一步：计算中心点并中心化
    Vec3d original_centroid;
    std::vector<Vec3d> centered_points = center_points_to_origin(points, original_centroid);
    
    BOOST_LOG_TRIVIAL(info) << "🎯 Centering brim to origin. Original centroid: (" 
                           << original_centroid.x() << ", " << original_centroid.y() << ", " << original_centroid.z() << ")";
    
    // 第二步：对中心化后的点应用变换
    std::vector<Vec3d> transformed_centered_points;
    transformed_centered_points.reserve(centered_points.size());
    
    for (const Vec3d& pt : centered_points) {
        Vec3d transformed_pt = transform * pt;
        transformed_centered_points.push_back(transformed_pt);
    }
    
    // 第三步：将变换后的点恢复到原始中心位置
    // 注意：这里我们使用原始中心点，因为belt printer变换可能会改变几何关系
    // 但我们希望保持brim在打印床上的相对位置
    std::vector<Vec3d> final_points = restore_points_from_origin(transformed_centered_points, original_centroid);
    
    BOOST_LOG_TRIVIAL(info) << "✅ Applied belt printer transformation with centering to " << points.size() << " points";
    
    return final_points;
}

// 辅助函数：应用变换矩阵到三维点集合（原始版本，保留用于兼容）
static std::vector<Vec3d> apply_transform_to_points(const std::vector<Vec3d>& points, const Transform3d& transform) {
    std::vector<Vec3d> transformed_points;
    transformed_points.reserve(points.size());
    
    for (const Vec3d& pt : points) {
        Vec3d transformed_pt = transform * pt;
        transformed_points.push_back(transformed_pt);
    }
    
    return transformed_points;
}

// 辅助函数：计算结构化brim区域的中心点
static Vec3d calculate_brim_regions_centroid(const std::vector<BrimRegion3D>& brim_regions) {
    if (brim_regions.empty()) {
        return Vec3d::Zero();
    }
    
    Vec3d centroid = Vec3d::Zero();
    size_t total_points = 0;
    
    for (const BrimRegion3D& region : brim_regions) {
        // 计算外轮廓点的贡献
        for (const Vec3d& pt : region.contour_points) {
            centroid += pt;
            total_points++;
        }
        
        // 计算孔洞点的贡献
        for (const std::vector<Vec3d>& hole : region.hole_points) {
            for (const Vec3d& pt : hole) {
                centroid += pt;
                total_points++;
            }
        }
    }
    
    if (total_points > 0) {
        centroid /= double(total_points);
    }
    
    return centroid;
}

// 辅助函数：将结构化brim区域中心化到原点
static std::vector<BrimRegion3D> center_brim_regions_to_origin(
    const std::vector<BrimRegion3D>& brim_regions, 
    Vec3d& centroid_out) {
    
    centroid_out = calculate_brim_regions_centroid(brim_regions);
    
    std::vector<BrimRegion3D> centered_regions;
    centered_regions.reserve(brim_regions.size());
    
    for (const BrimRegion3D& region : brim_regions) {
        BrimRegion3D centered_region(region.object_id, region.region_index, region.is_support_brim);
        
        // 中心化外轮廓点
        centered_region.contour_points.reserve(region.contour_points.size());
        for (const Vec3d& pt : region.contour_points) {
            centered_region.contour_points.push_back(pt - centroid_out);
        }
        
        // 中心化孔洞点
        centered_region.hole_points.reserve(region.hole_points.size());
        for (const std::vector<Vec3d>& hole : region.hole_points) {
            std::vector<Vec3d> centered_hole;
            centered_hole.reserve(hole.size());
            for (const Vec3d& pt : hole) {
                centered_hole.push_back(pt - centroid_out);
            }
            centered_region.hole_points.push_back(std::move(centered_hole));
        }
        
        centered_regions.push_back(std::move(centered_region));
    }
    
    BOOST_LOG_TRIVIAL(debug) << "Brim regions centroid: (" << centroid_out.x() << ", " << centroid_out.y() << ", " << centroid_out.z() << ")";
    
    return centered_regions;
}

// 辅助函数：将中心化后的结构化brim区域恢复到原始位置
static std::vector<BrimRegion3D> restore_brim_regions_from_origin(
    const std::vector<BrimRegion3D>& centered_regions, 
    const Vec3d& original_centroid) {
    
    std::vector<BrimRegion3D> restored_regions;
    restored_regions.reserve(centered_regions.size());
    
    for (const BrimRegion3D& region : centered_regions) {
        BrimRegion3D restored_region(region.object_id, region.region_index, region.is_support_brim);
        
        // 恢复外轮廓点
        restored_region.contour_points.reserve(region.contour_points.size());
        for (const Vec3d& pt : region.contour_points) {
            restored_region.contour_points.push_back(pt + original_centroid);
        }
        
        // 恢复孔洞点
        restored_region.hole_points.reserve(region.hole_points.size());
        for (const std::vector<Vec3d>& hole : region.hole_points) {
            std::vector<Vec3d> restored_hole;
            restored_hole.reserve(hole.size());
            for (const Vec3d& pt : hole) {
                restored_hole.push_back(pt + original_centroid);
            }
            restored_region.hole_points.push_back(std::move(restored_hole));
        }
        
        restored_regions.push_back(std::move(restored_region));
    }
    
    return restored_regions;
}

// 🔧 新增：应用变换矩阵到结构化brim区域（不带中心化）
static std::vector<BrimRegion3D> apply_transform_to_brim_regions_direct(
    const std::vector<BrimRegion3D>& brim_regions, 
    const Transform3d& transform) {
    
    std::vector<BrimRegion3D> transformed_regions;
    transformed_regions.reserve(brim_regions.size());
    
    for (const BrimRegion3D& region : brim_regions) {
        BrimRegion3D transformed_region(region.object_id, region.region_index, region.is_support_brim);
        
        // 变换外轮廓点
        transformed_region.contour_points.reserve(region.contour_points.size());
        for (const Vec3d& pt : region.contour_points) {
            transformed_region.contour_points.push_back(transform * pt);
        }
        
        // 变换孔洞点
        transformed_region.hole_points.reserve(region.hole_points.size());
        for (const std::vector<Vec3d>& hole : region.hole_points) {
            std::vector<Vec3d> transformed_hole;
            transformed_hole.reserve(hole.size());
            for (const Vec3d& pt : hole) {
                transformed_hole.push_back(transform * pt);
            }
            transformed_region.hole_points.push_back(std::move(transformed_hole));
        }
        
        transformed_regions.push_back(std::move(transformed_region));
    }
    
    return transformed_regions;
}

// 🔧 改进：应用变换矩阵到结构化brim区域（带中心化处理）
static std::vector<BrimRegion3D> apply_transform_to_brim_regions(
    const std::vector<BrimRegion3D>& brim_regions, 
    const Transform3d& transform) {
    
    if (brim_regions.empty()) {
        return brim_regions;
    }
    
    // 第一步：计算中心点并中心化
    Vec3d original_centroid;
    std::vector<BrimRegion3D> centered_regions = center_brim_regions_to_origin(brim_regions, original_centroid);
    
    BOOST_LOG_TRIVIAL(info) << "🎯 Centering brim regions to origin. Original centroid: (" 
                           << original_centroid.x() << ", " << original_centroid.y() << ", " << original_centroid.z() << ")";
    
    // 第二步：对中心化后的区域应用变换
    std::vector<BrimRegion3D> transformed_centered_regions = apply_transform_to_brim_regions_direct(centered_regions, transform);
    
    // 第三步：将变换后的区域恢复到原始中心位置
    // 注意：这里我们使用原始中心点，因为belt printer变换可能会改变几何关系
    // 但我们希望保持brim在打印床上的相对位置
    std::vector<BrimRegion3D> final_regions = restore_brim_regions_from_origin(transformed_centered_regions, original_centroid);
    
    BOOST_LOG_TRIVIAL(info) << "✅ Applied belt printer transformation with centering to " << brim_regions.size() << " brim regions";
    
    return final_regions;
}

// 🆕 应用Z轴和Y轴偏移，让brim的内轮廓（孔洞）从Z=0开始，Y轴移动到模型中心
static std::vector<BrimRegion3D> apply_z_offset_to_brim_regions(
    const std::vector<BrimRegion3D>& brim_regions,
    double model_center_y = 0.0) {
    
    if (brim_regions.empty()) {
        return brim_regions;
    }
    
    // 🔧 第一步：找到内轮廓（孔洞）点的最小Z值
    double min_z = std::numeric_limits<double>::max();
    
    for (const BrimRegion3D& region : brim_regions) {
        // 检查孔洞点（hole_points），这些是真正的内轮廓，更接近物体
        for (const std::vector<Vec3d>& hole : region.hole_points) {
            for (const Vec3d& pt : hole) {
                min_z = std::min(min_z, pt.z());
            }
        }
    }
    
    // 确保找到了有效的最小Z值
    if (min_z == std::numeric_limits<double>::max()) {
        BOOST_LOG_TRIVIAL(warning) << "⚠️ No hole points (inner contours) found in brim regions, skipping Z-offset";
        return brim_regions;
    }
    
    // 如果最小Z值已经接近0，不需要偏移
    if (std::abs(min_z) < 0.001) {
        BOOST_LOG_TRIVIAL(info) << "🎯 Brim already starts near Z=0 (min_z=" << min_z << "), no offset needed";
        return brim_regions;
    }
    
    // 第二步：计算Z轴偏移量
    double z_offset = -min_z;  // 将内轮廓的最小Z值移动到0
    
    // 🆕 第三步：计算Y轴偏移量，将brim整体移动到模型中心Y位置
    // 计算brim当前的Y轴中心
    double brim_min_y = std::numeric_limits<double>::max();
    double brim_max_y = std::numeric_limits<double>::lowest();
    
    for (const BrimRegion3D& region : brim_regions) {
        // 检查外轮廓点
        for (const Vec3d& pt : region.contour_points) {
            brim_min_y = std::min(brim_min_y, pt.y());
            brim_max_y = std::max(brim_max_y, pt.y());
        }
        // 检查孔洞点
        for (const std::vector<Vec3d>& hole : region.hole_points) {
            for (const Vec3d& pt : hole) {
                brim_min_y = std::min(brim_min_y, pt.y());
                brim_max_y = std::max(brim_max_y, pt.y());
            }
        }
    }
    
    double brim_center_y = (brim_min_y + brim_max_y) * 0.5;  // brim当前的Y中心
    double y_offset = model_center_y - brim_center_y;  // 计算需要的Y偏移量
    
    BOOST_LOG_TRIVIAL(info) << "🎯 Applying Z-offset: " << z_offset << " (inner contour min_z was " << min_z << ")";
    BOOST_LOG_TRIVIAL(info) << "🎯 Applying Y-offset: " << y_offset 
                           << " (brim_center_y=" << brim_center_y 
                           << " → model_center_y=" << model_center_y << ")";
    
    // 第四步：应用Z轴和Y轴偏移到所有区域
    std::vector<BrimRegion3D> offset_regions;
    offset_regions.reserve(brim_regions.size());
    
    for (const BrimRegion3D& region : brim_regions) {
        BrimRegion3D offset_region(region.object_id, region.region_index, region.is_support_brim);
        
        // 🔧 同时应用Z轴和Y轴偏移到外轮廓点
        offset_region.contour_points.reserve(region.contour_points.size());
        for (const Vec3d& pt : region.contour_points) {
            offset_region.contour_points.push_back(Vec3d(
                pt.x(), 
                pt.y() + y_offset,  // 应用Y轴偏移
                pt.z() + z_offset   // 应用Z轴偏移
            ));
        }
        
        // 🔧 同时应用Z轴和Y轴偏移到孔洞点
        offset_region.hole_points.reserve(region.hole_points.size());
        for (const std::vector<Vec3d>& hole : region.hole_points) {
            std::vector<Vec3d> offset_hole;
            offset_hole.reserve(hole.size());
            for (const Vec3d& pt : hole) {
                offset_hole.push_back(Vec3d(
                    pt.x(), 
                    pt.y() + y_offset,  // 应用Y轴偏移
                    pt.z() + z_offset   // 应用Z轴偏移
                ));
            }
            offset_region.hole_points.push_back(std::move(offset_hole));
        }
        
        offset_regions.push_back(std::move(offset_region));
    }
    
    // 验证偏移结果
    double new_min_z = std::numeric_limits<double>::max();
    double new_max_z = std::numeric_limits<double>::lowest();
    double new_min_y = std::numeric_limits<double>::max();
    double new_max_y = std::numeric_limits<double>::lowest();
    
    for (const BrimRegion3D& region : offset_regions) {
        for (const Vec3d& pt : region.contour_points) {
            new_min_z = std::min(new_min_z, pt.z());
            new_max_z = std::max(new_max_z, pt.z());
            new_min_y = std::min(new_min_y, pt.y());
            new_max_y = std::max(new_max_y, pt.y());
        }
        for (const std::vector<Vec3d>& hole : region.hole_points) {
            for (const Vec3d& pt : hole) {
                new_min_z = std::min(new_min_z, pt.z());
                new_max_z = std::max(new_max_z, pt.z());
                new_min_y = std::min(new_min_y, pt.y());
                new_max_y = std::max(new_max_y, pt.y());
            }
        }
    }
    
    double new_center_y = (new_min_y + new_max_y) * 0.5;
    
    BOOST_LOG_TRIVIAL(info) << "✅ Z-offset applied successfully. New Z range: [" 
                           << new_min_z << ", " << new_max_z << "]";
    BOOST_LOG_TRIVIAL(info) << "✅ Y-offset applied successfully. New Y range: [" 
                           << new_min_y << ", " << new_max_y << "], center: " << new_center_y;
    
    return offset_regions;
}

// ========== 垂直Brim几何计算函数 ==========

// 检查brim区域是否与指定Z高度相交
static bool region_intersects_z_height(const BrimRegion3D& region, double layer_z, double tolerance = 0.001) {
    if (region.contour_points.empty()) {
        return false;
    }
    
    // 找到区域在Z方向的范围
    double min_z = region.contour_points[0].z();
    double max_z = region.contour_points[0].z();
    
    for (const Vec3d& pt : region.contour_points) {
        min_z = std::min(min_z, pt.z());
        max_z = std::max(max_z, pt.z());
    }
    
    // 检查孔洞的Z范围
    for (const std::vector<Vec3d>& hole : region.hole_points) {
        for (const Vec3d& pt : hole) {
            min_z = std::min(min_z, pt.z());
            max_z = std::max(max_z, pt.z());
        }
    }
    
    // 检查layer_z是否在[min_z, max_z]范围内
    return (layer_z >= min_z - tolerance) && (layer_z <= max_z + tolerance);
}

// 计算XZ轮廓在指定Z高度的X坐标范围
static std::vector<std::pair<double, double>> get_x_ranges_at_z(
    const std::vector<Vec3d>& contour_points, 
    double layer_z, 
    double tolerance = 0.001) {
    
    std::vector<std::pair<double, double>> x_ranges;
    
    if (contour_points.size() < 2) {
        return x_ranges;
    }
    
    std::vector<double> x_intersections;
    
    // 遍历轮廓的每条边
    for (size_t i = 0; i < contour_points.size(); ++i) {
        size_t next_i = (i + 1) % contour_points.size();
        
        const Vec3d& p1 = contour_points[i];
        const Vec3d& p2 = contour_points[next_i];
        
        // 检查边是否与layer_z相交
        double z1 = p1.z();
        double z2 = p2.z();
        
        if (std::abs(z1 - z2) < tolerance) {
            // 水平边，如果Z坐标匹配，添加整条边
            if (std::abs(z1 - layer_z) < tolerance) {
                x_intersections.push_back(p1.x());
                x_intersections.push_back(p2.x());
            }
        } else {
            // 非水平边，计算交点
            if ((z1 <= layer_z && layer_z <= z2) || (z2 <= layer_z && layer_z <= z1)) {
                // 线性插值计算X坐标
                double t = (layer_z - z1) / (z2 - z1);
                double x_intersection = p1.x() + t * (p2.x() - p1.x());
                x_intersections.push_back(x_intersection);
            }
        }
    }
    
    // 排序交点
    std::sort(x_intersections.begin(), x_intersections.end());
    
    // 将交点配对成范围
    for (size_t i = 0; i + 1 < x_intersections.size(); i += 2) {
        double x_min = x_intersections[i];
        double x_max = x_intersections[i + 1];
        
        if (x_max > x_min + tolerance) {  // 确保范围有效
            x_ranges.emplace_back(x_min, x_max);
        }
    }
    
    return x_ranges;
}

// 从XZ平面brim获取对应的Y坐标
static double get_y_from_xz_brim(const BrimRegion3D& region, double layer_z) {
    // 对于简化实现，我们使用区域的平均Y坐标
    // 在XZ平面变换后，原来的Y坐标信息可能存储在不同的位置
    
    if (region.contour_points.empty()) {
        return 0.0;
    }
    
    // 计算所有点的Y坐标平均值
    double y_sum = 0.0;
    size_t point_count = 0;
    
    for (const Vec3d& pt : region.contour_points) {
        y_sum += pt.y();
        point_count++;
    }
    
    for (const std::vector<Vec3d>& hole : region.hole_points) {
        for (const Vec3d& pt : hole) {
            y_sum += pt.y();
            point_count++;
        }
    }
    
    return point_count > 0 ? y_sum / point_count : 0.0;
}

// 前向声明
static void add_horizontal_lines_to_layer(Layer* layer, const std::vector<Line>& lines);
static void save_vertical_brim_paths_to_file(size_t layer_id, double layer_z, const ExtrusionEntityCollection& vertical_brim_paths);

// 🔧 改进：计算基于实际填充区域的横向填充线段
static std::vector<Line> calculate_horizontal_fill_lines(
    const std::vector<BrimRegion3D>& xz_brim_regions,
    double layer_z,
    double fill_spacing = 0.4) {  // 默认填充间距0.4mm
    
    std::vector<Line> horizontal_lines;
    
    for (const BrimRegion3D& region : xz_brim_regions) {
        if (!region_intersects_z_height(region, layer_z)) {
            continue;  // 该区域不与当前层相交
        }
        
        // 🔧 计算该层Z高度处的实际填充区域
        std::vector<std::pair<double, double>> contour_x_ranges = 
            get_x_ranges_at_z(region.contour_points, layer_z);
        
        if (contour_x_ranges.empty()) {
            continue;  // 没有有效的X范围
        }
        
        // 计算孔洞的X范围（需要从填充中排除）
        std::vector<std::vector<std::pair<double, double>>> hole_x_ranges;
        for (const std::vector<Vec3d>& hole : region.hole_points) {
            std::vector<std::pair<double, double>> hole_ranges = get_x_ranges_at_z(hole, layer_z);
            if (!hole_ranges.empty()) {
                hole_x_ranges.push_back(hole_ranges);
            }
        }
        
        // 获取该区域的Y坐标
        double y_position = get_y_from_xz_brim(region, layer_z);
        
        // 🔧 为每个X范围生成完整的横向线段
        for (const auto& [x_min, x_max] : contour_x_ranges) {
            double range_width = x_max - x_min;
            
            if (range_width < 0.01) {  // 忽略过小的范围
                continue;
            }
            
            // 🎯 生成跨越整个X范围的横向线段
            // 这样每一层上就是完整的横向线段，而不是多个点
            
            // 检查是否有孔洞需要分割线段
            std::vector<std::pair<double, double>> valid_segments;
            
            if (hole_x_ranges.empty()) {
                // 没有孔洞，生成完整线段
                valid_segments.push_back({x_min, x_max});
            } else {
                // 有孔洞，需要分割线段
                std::vector<double> split_points = {x_min, x_max};
                
                // 收集所有孔洞的边界点
                for (const auto& hole_ranges : hole_x_ranges) {
                    for (const auto& [hole_x_min, hole_x_max] : hole_ranges) {
                        if (hole_x_min > x_min && hole_x_min < x_max) {
                            split_points.push_back(hole_x_min);
                        }
                        if (hole_x_max > x_min && hole_x_max < x_max) {
                            split_points.push_back(hole_x_max);
                        }
                    }
                }
                
                // 排序分割点
                std::sort(split_points.begin(), split_points.end());
                split_points.erase(std::unique(split_points.begin(), split_points.end()), split_points.end());
                
                // 生成有效的线段（排除孔洞区域）
                for (size_t i = 0; i + 1 < split_points.size(); ++i) {
                    double seg_start = split_points[i];
                    double seg_end = split_points[i + 1];
                    double seg_center = (seg_start + seg_end) * 0.5;
                    
                    // 检查线段中心是否在孔洞内
                    bool is_in_hole = false;
                    for (const auto& hole_ranges : hole_x_ranges) {
                        for (const auto& [hole_x_min, hole_x_max] : hole_ranges) {
                            if (seg_center >= hole_x_min && seg_center <= hole_x_max) {
                                is_in_hole = true;
                                break;
                            }
                        }
                        if (is_in_hole) break;
                    }
                    
                    if (!is_in_hole && (seg_end - seg_start) > 0.01) {  // 线段足够长
                        valid_segments.push_back({seg_start, seg_end});
                    }
                }
            }
            
            // 生成横向线段
            for (const auto& [seg_start, seg_end] : valid_segments) {
                Line horizontal_line(
                    Point(scale_(seg_start), scale_(y_position)),
                    Point(scale_(seg_end), scale_(y_position))
                );
                horizontal_lines.push_back(horizontal_line);
                
                BOOST_LOG_TRIVIAL(debug) << "Generated horizontal line from X=" << seg_start 
                                        << " to X=" << seg_end << " at Y=" << y_position 
                                        << " Z=" << layer_z;
            }
        }
    }
    
    BOOST_LOG_TRIVIAL(debug) << "Generated " << horizontal_lines.size() 
                            << " horizontal fill lines for layer Z=" << layer_z 
                            << " with spacing=" << fill_spacing;
    
    return horizontal_lines;
}

// 为每层生成垂直brim填充线段
void BeltPrinterHelper::generate_vertical_brim_for_layers(
    const std::vector<BrimRegion3D>& transformed_brim_regions,
    PrintObject* print_object) {
    
    if (transformed_brim_regions.empty() || !print_object) {
        BOOST_LOG_TRIVIAL(warning) << "No transformed brim regions or invalid print object";
        return;
    }
    
    BOOST_LOG_TRIVIAL(info) << "🎯 Generating vertical brim for " << print_object->layers().size() << " layers";
    
    // 🔧 修复：先清空所有层的垂直brim路径，避免叠加
    BOOST_LOG_TRIVIAL(info) << "🧹 Clearing existing vertical brim paths to prevent accumulation";
    for (Layer* layer : print_object->layers()) {
        if (layer) {
            // 使用ExtrusionEntityCollection的clear()方法正确释放内存
            layer->vertical_brim_paths.clear();
        }
    }
    
    size_t total_lines_generated = 0;
    
    // 遍历每一层
    for (size_t layer_id = 0; layer_id < print_object->layers().size(); ++layer_id) {
        Layer* layer = print_object->layers()[layer_id];
        if (!layer) {
            continue;
        }
        
        double layer_z = layer->slice_z;
        
        // 计算该层的横向填充线段
        std::vector<Line> horizontal_lines = calculate_horizontal_fill_lines(
            transformed_brim_regions, 
            layer_z, 
            0.4  // 填充间距，后续可以从配置中获取
        );
        
        if (!horizontal_lines.empty()) {
            // 转换为ExtrusionPath并添加到层
            add_horizontal_lines_to_layer(layer, horizontal_lines);
            total_lines_generated += horizontal_lines.size();
            
            BOOST_LOG_TRIVIAL(debug) << "Layer " << layer_id << " (Z=" << layer_z 
                                    << "): added " << horizontal_lines.size() << " vertical brim lines";
        }
    }
    
    BOOST_LOG_TRIVIAL(info) << "✅ Generated " << total_lines_generated 
                           << " total vertical brim lines across all layers";
}

// 将横向线段添加到层
static void add_horizontal_lines_to_layer(Layer* layer, const std::vector<Line>& lines) {
    if (!layer || lines.empty()) {
        return;
    }
    
    // 获取brim的挤出参数
    const PrintObject* print_object = layer->object();
    if (!print_object) {
        return;
    }
    
    // 使用与普通brim相似的挤出参数
    const PrintConfig& print_config = print_object->print()->config();
    double nozzle_diameter = print_config.nozzle_diameter.get_at(0);
    double extrusion_width = nozzle_diameter * 1.125;  // 默认挤出宽度
    double layer_height = layer->height;
    
    // 为每条线段创建ExtrusionPath并直接添加到layer的vertical_brim_paths
    for (const Line& line : lines) {
        ExtrusionPath* path = new ExtrusionPath();
        path->polyline.points = {line.a, line.b};
        path->set_extrusion_role(erBrim);  // 使用brim角色
        path->width = extrusion_width;
        path->height = layer_height;
        
        // 🆕 直接添加到layer的垂直brim路径集合
        layer->vertical_brim_paths.entities.push_back(path);
        
        BOOST_LOG_TRIVIAL(debug) << "Added vertical brim extrusion path to layer " << layer->id() 
                                << ": width=" << path->width << ", height=" << path->height
                                << ", from (" << unscale_(line.a.x()) << "," << unscale_(line.a.y()) 
                                << ") to (" << unscale_(line.b.x()) << "," << unscale_(line.b.y()) << ")";
    }
    
    // 🔧 同时保存垂直brim路径到文件（用于调试和验证）
    // save_vertical_brim_paths_to_file(layer->id(), layer->slice_z, layer->vertical_brim_paths);
}

// 保存垂直brim路径到文件
static void save_vertical_brim_paths_to_file(
    size_t layer_id, 
    double layer_z, 
    const ExtrusionEntityCollection& vertical_brim_paths) {
    
    if (vertical_brim_paths.entities.empty()) {
        return;
    }
    
    // 生成文件名
    std::string filename = "vertical_brim_layer_" + std::to_string(layer_id) + 
                          "_z" + std::to_string(layer_z) + ".txt";
    
    try {
        std::ofstream file(filename);
        if (!file.is_open()) {
            BOOST_LOG_TRIVIAL(error) << "Failed to open file for writing: " << filename;
            return;
        }
        
        file << "# Vertical Brim Paths for Layer " << layer_id << " (Z=" << layer_z << ")\n";
        file << "# Format: PathIndex StartX StartY EndX EndY Width Height Role\n";
        file << "# Coordinates in mm\n\n";
        
        for (size_t i = 0; i < vertical_brim_paths.entities.size(); ++i) {
            const ExtrusionEntity* entity = vertical_brim_paths.entities[i];
            const ExtrusionPath* path = dynamic_cast<const ExtrusionPath*>(entity);
            
            if (path && path->polyline.points.size() >= 2) {
                const Point& start = path->polyline.points.front();
                const Point& end = path->polyline.points.back();
                
                file << std::fixed << std::setprecision(3)
                     << i << " "
                     << unscale_(start.x()) << " " << unscale_(start.y()) << " "
                     << unscale_(end.x()) << " " << unscale_(end.y()) << " "
                     << path->width << " " << path->height << " "
                     << path->role() << "\n";
            }
        }
        
        file.close();
        BOOST_LOG_TRIVIAL(info) << "💾 Saved " << vertical_brim_paths.entities.size() 
                               << " vertical brim paths to: " << filename;
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "Error saving vertical brim paths: " << e.what();
    }
}

// 🔧 新增：保存结构化brim区域到文件
static void save_structured_brim_regions_to_file(
    const std::vector<BrimRegion3D>& brim_regions, 
    const std::string& filename, 
    const std::string& description) {
    
    try {
        std::ofstream file(filename);
        if (!file.is_open()) {
            BOOST_LOG_TRIVIAL(error) << "Failed to open file for writing: " << filename;
            return;
        }
        
        file << std::fixed << std::setprecision(6);
        file << "# " << description << "\n";
        file << "# Format: ObjectID RegionIndex IsSupportBrim ContourType PointIndex X Y Z\n";
        file << "# ContourType: 0=outer_contour, 1=hole_0, 2=hole_1, etc.\n";
        file << "# Coordinates are in mm units\n\n";
        
        for (const BrimRegion3D& region : brim_regions) {
            file << "# Object " << region.object_id.id 
                 << " Region " << region.region_index 
                 << " (" << (region.is_support_brim ? "Support" : "Normal") << " Brim)\n";
            
            // 保存外轮廓
            file << "# Outer contour (" << region.contour_points.size() << " points)\n";
            for (size_t pt_idx = 0; pt_idx < region.contour_points.size(); ++pt_idx) {
                const Vec3d& pt = region.contour_points[pt_idx];
                file << region.object_id.id << " " << region.region_index << " " 
                     << (region.is_support_brim ? 1 : 0) << " 0 " << pt_idx << " "
                     << pt.x() << " " << pt.y() << " " << pt.z() << "\n";
            }
            
            // 保存孔洞
            for (size_t hole_idx = 0; hole_idx < region.hole_points.size(); ++hole_idx) {
                const std::vector<Vec3d>& hole = region.hole_points[hole_idx];
                file << "# Hole " << hole_idx << " (" << hole.size() << " points)\n";
                for (size_t pt_idx = 0; pt_idx < hole.size(); ++pt_idx) {
                    const Vec3d& pt = hole[pt_idx];
                    file << region.object_id.id << " " << region.region_index << " " 
                         << (region.is_support_brim ? 1 : 0) << " " << (hole_idx + 1) << " " << pt_idx << " "
                         << pt.x() << " " << pt.y() << " " << pt.z() << "\n";
                }
            }
            file << "\n";
        }
        
        file.close();
        BOOST_LOG_TRIVIAL(info) << "Successfully saved " << brim_regions.size() 
                               << " structured brim regions to file: " << filename;
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "Error saving structured brim regions to file: " << e.what();
    }
}

// 为带式打印机生成和处理brim数据
void BeltPrinterHelper::generate_belt_printer_brim(
    const std::map<ObjectID, ExPolygons>& brimAreaMap,
    const std::map<ObjectID, ExPolygons>& supportBrimAreaMap,
    const Print& print)
{
    BOOST_LOG_TRIVIAL(info) << "🎯 Starting belt printer brim generation and processing";
    
    try {
        // 🔧 第一步：使用结构化方法收集所有brim区域数据
        std::vector<BrimRegion3D> original_brim_regions = convert_expolygons_to_structured_3d(
            brimAreaMap, supportBrimAreaMap, 0.0);
        
        if (original_brim_regions.empty()) {
            BOOST_LOG_TRIVIAL(warning) << "No brim data found to process";
            return;
        }
        
        BOOST_LOG_TRIVIAL(info) << "📊 Collected " << original_brim_regions.size() << " brim regions:";
        
        // 统计信息
        size_t normal_brim_count = 0;
        size_t support_brim_count = 0;
        for (const BrimRegion3D& region : original_brim_regions) {
            if (region.is_support_brim) {
                support_brim_count++;
            } else {
                normal_brim_count++;
            }
            BOOST_LOG_TRIVIAL(debug) << "  - Object " << region.object_id.id 
                                    << " Region " << region.region_index 
                                    << " (" << (region.is_support_brim ? "Support" : "Normal") << "): "
                                    << region.contour_points.size() << " contour points, "
                                    << region.hole_points.size() << " holes";
        }
        
        BOOST_LOG_TRIVIAL(info) << "  - Normal brim regions: " << normal_brim_count;
        BOOST_LOG_TRIVIAL(info) << "  - Support brim regions: " << support_brim_count;
        
        // 保存原始结构化brim数据
        BOOST_LOG_TRIVIAL(info) << "💾 Saving original structured brim data";
        save_structured_brim_regions_to_file(original_brim_regions, 
            "brim_structured_original.txt", "Original Structured Brim Regions (Z=0)");
        
        // 🔧 计算并显示原始brim的中心点信息
        Vec3d original_centroid = calculate_brim_regions_centroid(original_brim_regions);
        BOOST_LOG_TRIVIAL(info) << "📍 Original brim centroid: (" 
                               << original_centroid.x() << ", " << original_centroid.y() << ", " << original_centroid.z() << ")";
        
        // 🔧 兼容性：同时保存为点云格式（用于向后兼容）
        std::vector<Vec3d> all_brim_points_3d;
        for (const BrimRegion3D& region : original_brim_regions) {
            all_brim_points_3d.insert(all_brim_points_3d.end(), 
                region.contour_points.begin(), region.contour_points.end());
            for (const std::vector<Vec3d>& hole : region.hole_points) {
                all_brim_points_3d.insert(all_brim_points_3d.end(), hole.begin(), hole.end());
            }
        }
        // save_3d_points_to_file(all_brim_points_3d, "brim_3d_original.txt", "Original 3D Brim Points (Z=0)");
        
        // 第二步：获取belt printer变换矩阵并应用变换
        // 检查是否需要belt printer变换
        double gantry_angle = 0.0; // 默认值，实际应该从print配置中获取
        
        // 尝试从print对象中获取gantry_angle
        // 这里需要根据实际的Print类结构来获取gantry_angle
        // 暂时使用默认值45度作为示例
        if (print.objects().size() > 0) {
            // 假设所有对象使用相同的gantry_angle
            // 实际实现中需要从配置中获取
            gantry_angle = 45.0; // 示例值
        }
        
        if (needs_belt_transformation(gantry_angle)) {
            BOOST_LOG_TRIVIAL(info) << "🔄 Applying belt printer transformation (gantry_angle: " << gantry_angle << "°)";
            
            // 创建正确的belt printer变换矩阵
            Transform3d belt_transform = Transform3d::Identity();
            
            if (std::abs(gantry_angle) > EPSILON) {
                double angle_rad = Geometry::deg2rad(gantry_angle);
                double cos_angle_val = std::cos(angle_rad);
                double sec_angle = 1.0 / cos_angle_val;  // secant of the angle
                
                // 使用与trafo_centered_for_angled_printer_by_volume相同的变换矩阵
                belt_transform.matrix() <<
                    1.000000,  0.000000,  0.000000,    0.000000,
                    0.000000,  0.000000,  sec_angle,   0.000000,
                    0.000000, -1.000000,  1.000000,    0.000000,
                    0.000000,  0.000000,  0.000000,    1.000000;
                
                BOOST_LOG_TRIVIAL(debug) << "Belt transform matrix for brim:\n" << belt_transform.matrix();
            }
            
            // 🔧 应用变换到结构化brim区域（保持完整的区域结构）
            BOOST_LOG_TRIVIAL(info) << "🎯 Applying transformation to structured brim regions";
            std::vector<BrimRegion3D> transformed_brim_regions = apply_transform_to_brim_regions(
                original_brim_regions, belt_transform);
            
            // 🔧 计算模型在平台坐标系下的中心Y坐标
            double model_center_y = 0.0;  // 默认值
            if (!print.objects().empty()) {
                // 计算所有打印对象的Y坐标范围
                double min_y = std::numeric_limits<double>::max();
                double max_y = std::numeric_limits<double>::lowest();
                
                for (const PrintObject* obj : print.objects()) {
                    if (obj && obj->model_object()) {
                        const BoundingBoxf3& bbox = obj->model_object()->bounding_box_exact();
                        min_y = std::min(min_y, bbox.min.y());
                        max_y = std::max(max_y, bbox.max.y());
                    }
                }
                
                if (min_y != std::numeric_limits<double>::max()) {
                    model_center_y = (min_y + max_y) * 0.5;
                }
            }
            
            // 🔧 应用Z轴和Y轴偏移，让变换后的brim从Z=0开始，Y轴移动到模型中心
            BOOST_LOG_TRIVIAL(info) << "🎯 Applying Z and Y offsets (model_center_y=" << model_center_y << ")";
            transformed_brim_regions = apply_z_offset_to_brim_regions(transformed_brim_regions, model_center_y);
            
            // 保存变换后的结构化brim数据
            BOOST_LOG_TRIVIAL(info) << "💾 Saving transformed structured brim data";
            save_structured_brim_regions_to_file(transformed_brim_regions, 
                "brim_structured_transformed.txt", "Transformed Structured Brim Regions (Belt Printer Applied)");
            
            // 🔧 验证：变换后仍然可以识别每个brim区域
            BOOST_LOG_TRIVIAL(info) << "✅ Verification: After transformation, we can still identify:";
            for (const BrimRegion3D& region : transformed_brim_regions) {
                BOOST_LOG_TRIVIAL(info) << "  - Object " << region.object_id.id 
                                       << " Region " << region.region_index 
                                       << " (" << (region.is_support_brim ? "Support" : "Normal") << " Brim): "
                                       << region.contour_points.size() << " contour points, "
                                       << region.hole_points.size() << " holes";
            }
            
            // 🔧 兼容性：同时保存为点云格式（用于向后兼容）
            std::vector<Vec3d> transformed_brim_points;
            for (const BrimRegion3D& region : transformed_brim_regions) {
                transformed_brim_points.insert(transformed_brim_points.end(), 
                    region.contour_points.begin(), region.contour_points.end());
                for (const std::vector<Vec3d>& hole : region.hole_points) {
                    transformed_brim_points.insert(transformed_brim_points.end(), hole.begin(), hole.end());
                }
            }
                            // save_3d_points_to_file(transformed_brim_points, "brim_3d_transformed.txt", 
            //                     "Transformed 3D Brim Points (Belt Printer Applied)");
            
            // 🆕 为每个PrintObject生成垂直brim
            BOOST_LOG_TRIVIAL(info) << "🎯 Starting vertical brim generation for all print objects";
            for (const PrintObject* print_object : print.objects()) {
                if (print_object && !print_object->layers().empty()) {
                    BOOST_LOG_TRIVIAL(info) << "🎯 Generating vertical brim for PrintObject: " << print_object->model_object()->name;
                    
                    // 调用垂直brim生成函数
                    generate_vertical_brim_for_layers(
                        transformed_brim_regions, 
                        const_cast<PrintObject*>(print_object)  // 需要非const指针来修改层
                    );
                }
            }
            
        } else {
            BOOST_LOG_TRIVIAL(info) << "ℹ️ No belt printer transformation needed (gantry_angle: " << gantry_angle << "°)";
        }
        
        BOOST_LOG_TRIVIAL(info) << "✅ Belt printer brim processing completed successfully";
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "❌ Error in belt printer brim processing: " << e.what();
    }
}

} // namespace Slic3r