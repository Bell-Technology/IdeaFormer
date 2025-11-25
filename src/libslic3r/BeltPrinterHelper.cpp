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
    {
        BOOST_LOG_TRIVIAL(debug) << "Using cached transformation and bounding box for volume";
        return get_volume_transform_cache(pTargetVolume, "belt_printer", gantry_angle);
    }

    set_volume_backup_cache(pTargetVolume, "belt_printer", base_trafo, gantry_angle);
    
    // 定义行优先的 Transform 类型
    // Eigen::Transform<double, 3, Eigen::Affine, Eigen::DontAlign>;
    using Transform3dRowMajor = Eigen::Transform<double, 3, Eigen::Affine, Eigen::RowMajor>;
    Transform3dRowMajor t_row = base_trafo;  // 从列优先转换为行优先
    
    if (std::abs(gantry_angle) > EPSILON) {
        // Create the specific belt printer transformation matrix
        Transform3d belt_transform_base = create_belt_transform_matrix(gantry_angle);
        Transform3dRowMajor belt_transform = belt_transform_base;
        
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
        
        // 缓存变形后的包围盒
        set_volume_bbox_cache(pTargetVolume, "belt_printer", final_bbox, gantry_angle);
        BOOST_LOG_TRIVIAL(debug) << "Cached transformed bounding box for volume";
        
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

Transform3d BeltPrinterHelper::create_belt_transform_matrix(double gantry_angle)
{
    Transform3d belt_transform = Transform3d::Identity();
    
    if (std::abs(gantry_angle) > EPSILON) {
        double angle_rad = Geometry::deg2rad(gantry_angle);
        double cos_angle_val = std::cos(angle_rad);
        double sec_angle = 1.0 / cos_angle_val;  // secant of the angle
        
        // 带式打印机变换矩阵
        belt_transform.matrix() <<
            1.000000,  0.000000,  0.000000,    0.000000,
            0.000000,  0.000000,  sec_angle,   0.000000,
            0.000000, -1.000000,  1.000000,    0.000000,
            0.000000,  0.000000,  0.000000,    1.000000;
        
        BOOST_LOG_TRIVIAL(debug) << "Created belt transform matrix for angle " << gantry_angle << "°:\n" << belt_transform.matrix();
    }
    
    return belt_transform;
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
    
    // 获取PrintObject的原始变换矩阵，但需要考虑PrintInstance的位置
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
    float first_layer_z = 0.2f; // 1mm的很小高度来捕获底层
    
    // 如果有层高信息，进行验证但不覆盖动态计算的结果
    if (!print_object->layers().empty()) {
        const Layer* first_layer = print_object->layers().front();
    }
    
    try {
        // 对mesh进行切片，获取第一层的轮廓
        std::vector<float> zs = { first_layer_z };
        std::vector<ExPolygons> sliced_layers = slice_mesh_ex(
            raw_mesh.its, zs, slicing_params);
        
        /* if (!sliced_layers.empty() && !sliced_layers[0].empty()) {
            ExPolygons base_contours = std::move(sliced_layers[0]);
            
            // 直接使用基础轮廓，不应用实例偏移
            contours = base_contours;
            BOOST_LOG_TRIVIAL(debug) << "Using base contours without instance offset";
        }  */
    if (!sliced_layers.empty() && !sliced_layers[0].empty()) {
        ExPolygons base_contours = std::move(sliced_layers[0]);

        BOOST_LOG_TRIVIAL(warning) << "🔍 Before union_ex: " << base_contours.size() << " polygons";

        // ✅ 只传入外轮廓，避免误识别 holes
        Polygons outer_only;
        for (const ExPolygon& expoly : base_contours) {
            outer_only.push_back(expoly.contour);
        }

        // contours = union_ex(outer_only);
        // contours = std::move(base_contours);
        ExPolygons corrected;
        std::unordered_map<size_t, size_t> hole_to_outer; // hole_index → outer_index

        for (size_t i = 0; i < base_contours.size(); ++i) {
            ExPolygon new_poly = base_contours[i];
        
            for (size_t j = 0; j < base_contours.size(); ++j) {
                if (i == j || hole_to_outer.count(j)) continue;
            
                const ExPolygon& candidate = base_contours[j];
            
                ExPolygons subject = { ExPolygon(candidate.contour) };
                ExPolygon clip(base_contours[i].contour);
            
                if (diff_ex(subject, clip, ApplySafetyOffset::Yes).empty()) {
                    new_poly.holes.push_back(candidate.contour);
                    hole_to_outer[j] = i; // 记录归属，避免重复 push
                }
            }
        
            corrected.push_back(new_poly);
        }

        // 最后只保留未被归属为 hole 的轮廓
        ExPolygons final;
        for (size_t i = 0; i < corrected.size(); ++i) {
            if (hole_to_outer.count(i)) continue; // 这个轮廓是 hole，被归属了，跳过
            final.push_back(corrected[i]);
        }

        contours = std::move(final);


        BOOST_LOG_TRIVIAL(warning) << "✅ After union_ex: " << contours.size() << " ExPolygons with holes correctly identified";
    } else {
            BOOST_LOG_TRIVIAL(warning) << "No contours found at first layer Z=" << first_layer_z;
        }
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "Error during mesh slicing: " << e.what();
    }
    

    size_t index = 0;
    for (const ExPolygon& poly : contours) {
        BOOST_LOG_TRIVIAL(warning) << "Contour #" << index << " has " << poly.contour.points.size() << " points";
        for (size_t h = 0; h < poly.holes.size(); ++h) {
            BOOST_LOG_TRIVIAL(warning) << "  Hole #" << h << " has " << poly.holes[h].points.size() << " points";
        }
        index++;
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

void BeltPrinterHelper::set_volume_bbox_cache(const ModelVolume* volume, const std::string& key, const BoundingBoxf3& bbox, double gantry_angle)
{
    TransformCache& cache = s_transform_cache[volume];
    cache.result_bbox = bbox;
    cache.key = key;
    cache.gantry_angle = gantry_angle;
}

BoundingBoxf3 BeltPrinterHelper::get_volume_transformed_bbox(const ModelVolume* volume, const std::string& key, double gantry_angle)
{
    auto it = s_transform_cache.find(volume);
    if (it != s_transform_cache.end() && 
        it->second.key == key && 
        std::abs(it->second.gantry_angle - gantry_angle) < EPSILON) {
        return it->second.result_bbox;
    }
    return BoundingBoxf3(); // 返回空包围盒
}

bool BeltPrinterHelper::has_volume_transformed_bbox(const ModelVolume* volume, const std::string& key, double gantry_angle)
{
    auto it = s_transform_cache.find(volume);
    if (it == s_transform_cache.end()) {
        return false;
    }
    
    const TransformCache& cache = it->second;
    return (cache.key == key && std::abs(cache.gantry_angle - gantry_angle) < EPSILON);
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

            // size_t index = 0;
            // for (const ExPolygon& poly : contours) {
                // BOOST_LOG_TRIVIAL(warning) << "Contour #" << index << " has " << poly.contour.points.size() << " points";
                // for (size_t h = 0; h < poly.holes.size(); ++h) {
                //     BOOST_LOG_TRIVIAL(warning) << "  Hole #" << h << " has " << poly.holes[h].points.size() << " points";
                // }
            //     index++;
            // }
        BOOST_LOG_TRIVIAL(warning) << "expoly.contour.points: " << expoly.contour.points.size();
        BOOST_LOG_TRIVIAL(warning) << "expoly.holes.size(): " << expoly.holes.size();
            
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
        BOOST_LOG_TRIVIAL(warning) << "region.contour_points.size(): " << region.contour_points.size();
        BOOST_LOG_TRIVIAL(warning) << "region.hole_points.size(): " << region.hole_points.size();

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

// 辅助函数：将中心化后的结构化brim区域恢复到原始位置（不恢复，保持在原点）
static std::vector<BrimRegion3D> restore_brim_regions_from_origin(
    const std::vector<BrimRegion3D>& centered_regions, 
    const Vec3d& original_centroid) {
    
    // 🔧 修改：不恢复到原始位置，保持在居中状态（与模型坐标系一致）
    
    // 直接返回居中的区域，不做任何位移
    return centered_regions;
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

// 🔧 改进：应用变换矩阵到结构化brim区域（带中心化处理，保持在居中坐标系）
static std::vector<BrimRegion3D> apply_transform_to_brim_regions(
    const std::vector<BrimRegion3D>& brim_regions, 
    const Transform3d& transform) {
    
    if (brim_regions.empty()) {
        return brim_regions;
    }
    
    // 第一步：计算中心点并中心化
    Vec3d original_centroid;
    std::vector<BrimRegion3D> centered_regions = center_brim_regions_to_origin(brim_regions, original_centroid);
    
    // 第二步：对中心化后的区域应用变换
    std::vector<BrimRegion3D> transformed_centered_regions = apply_transform_to_brim_regions_direct(centered_regions, transform);
    
    // 🔧 第三步（修改）：不恢复到原始位置，保持在居中坐标系
    // 这样 Brim 和模型都在相同的居中坐标系中，可以直接对齐
    std::vector<BrimRegion3D> final_regions = restore_brim_regions_from_origin(transformed_centered_regions, original_centroid);
    
    return final_regions;
}


// 🆕 结构体：保存每个对象的底面接触信息
struct ObjectContactInfo {
    ObjectID object_id;
    Vec3d bottom_contact_point;    // 变换后的底面z中心点
    Vec3d bottom_contact_point_min;    // 变换后的底面zmin点
    Vec3d platform_center;         // 平台坐标系下的中心位置
    bool valid;
    
    ObjectContactInfo() : object_id(0), bottom_contact_point(Vec3d::Zero()), bottom_contact_point_min(Vec3d::Zero()),
                         platform_center(Vec3d::Zero()), valid(false) {}
};

// 🆕 辅助函数：为单个对象计算底面接触信息
static ObjectContactInfo calculate_object_contact_info(
    const PrintObject* print_object, 
    double gantry_angle) {
    
    ObjectContactInfo info;
    info.object_id = print_object->id();
    
    if (!print_object || !print_object->model_object()) {
        return info;
    }
    
    const ModelObject* model_obj = print_object->model_object();
    if (model_obj->volumes.empty()) {
        return info;
    }
    
    // 获取模型的完整变换矩阵（包括Z轴旋转）
    const ModelVolume* first_volume = model_obj->volumes.front();
    
    // 🔧 关键：获取模型实例在打印床上的位置偏移
    Vec3d instance_offset = Vec3d::Zero();
    if (!model_obj->instances.empty()) {
        const Geometry::Transformation& trsf = model_obj->instances[0]->get_transformation();
        instance_offset = trsf.get_offset();
    }
    
    // 获取模型的旋转/缩放变换（不包括位移）
    Transform3d model_transform = Transform3d::Identity();
    if (!model_obj->instances.empty()) {
        const Geometry::Transformation& trsf = model_obj->instances[0]->get_transformation();
        model_transform = trsf.get_matrix_no_offset();
    }
    
    // 使用模型的完整变换矩阵进行皮带打印机变换
    Transform3d belt_trafo = BeltPrinterHelper::trafo_centered_for_angled_printer_by_volume(
        gantry_angle, first_volume, model_transform);
    
    // 获取变换后的包围盒
    auto transformed_bbox = first_volume->mesh().transformed_bounding_box(belt_trafo);
    double bottom_plane_y = transformed_bbox.min.y();
    
    // 🔧 从变换后的mesh顶点中找底面（Y=bottom_plane_y）上的所有顶点
    // 然后计算这些顶点的 bbox 中心（用于与 Brim 对齐）
    double tolerance = 0.2;  // 1mm容差
    double min_z_on_bottom_plane = std::numeric_limits<double>::max();
    double max_z_on_bottom_plane = std::numeric_limits<double>::lowest();
    double center_z_on_bottom_plane = 0.0;
    bool found_bottom_vertex = false;
    
    // 收集底面上所有顶点（用于计算 bbox）
    std::vector<Vec3d> bottom_plane_vertices;
    
    try {
        const indexed_triangle_set& its = first_volume->mesh().its;
        
        // 收集底面（Y=min_y）上的所有顶点，包括凹陷区域
        for (const Vec3f& vertex : its.vertices) {
            Vec3d transformed_vertex = belt_trafo * vertex.cast<double>();
            
            // 只限制Y坐标，不限制Z（包括内部凹陷）
            if (std::abs(transformed_vertex.y() - bottom_plane_y) <= tolerance) {
                bottom_plane_vertices.push_back(transformed_vertex);
                
                // 同时记录最小Z（用于接触点）
                if (transformed_vertex.z() < min_z_on_bottom_plane) {
                    min_z_on_bottom_plane = transformed_vertex.z();
                    found_bottom_vertex = true;
                }
                // ✅ 记录最大 Z（用于厚度分析或支撑判断）
                if (transformed_vertex.z() > max_z_on_bottom_plane) {
                    max_z_on_bottom_plane = transformed_vertex.z();
                }
            }
        }
        if (found_bottom_vertex) {
            center_z_on_bottom_plane = 0.5 * (min_z_on_bottom_plane + max_z_on_bottom_plane);
        }
        
        // 🔧 计算底面的边界框中心（XY平面）
        // 使用底面顶点的bbox中心，而不是顶点平均值
        double bottom_face_center_x = transformed_bbox.center().x();  // 默认值
        double bottom_face_center_y = bottom_plane_y;  // 默认值
        
        if (!bottom_plane_vertices.empty()) {
            double min_x = std::numeric_limits<double>::max();
            double max_x = std::numeric_limits<double>::lowest();
            double min_y = std::numeric_limits<double>::max();
            double max_y = std::numeric_limits<double>::lowest();
            
            for (const Vec3d& v : bottom_plane_vertices) {
                min_x = std::min(min_x, v.x());
                max_x = std::max(max_x, v.x());
                min_y = std::min(min_y, v.y());
                max_y = std::max(max_y, v.y());
            }
            
            bottom_face_center_x = (min_x + max_x) * 0.5;  // bbox中心
            bottom_face_center_y = (min_y + max_y) * 0.5;  // bbox中心
        }
        
        // 底面接触点（用于 Z 对齐）
        if (found_bottom_vertex) {
            info.bottom_contact_point = Vec3d(
                bottom_face_center_x,   // 2D投影中心 X
                bottom_face_center_y,   // 2D投影中心 Y
                center_z_on_bottom_plane   // 底面中心 Z
                // min_z_on_bottom_plane   // 底面最低 Z
            );
            info.bottom_contact_point_min = Vec3d(
                bottom_face_center_x,   // 2D投影中心 X
                bottom_face_center_y,   // 2D投影中心 Y
                // center_z_on_bottom_plane   // 底面中心 Z
                min_z_on_bottom_plane   // 底面最低 Z
            );
        } else {
            info.bottom_contact_point = Vec3d(
                transformed_bbox.center().x(),  // 退化到整体 bbox 中心
                bottom_plane_y,
                transformed_bbox.center().z()
                // transformed_bbox.min.z()
            );
            info.bottom_contact_point_min = Vec3d(
                transformed_bbox.center().x(),  // 退化到整体 bbox 中心
                bottom_plane_y,
                // transformed_bbox.center().z()
                transformed_bbox.min.z()
            );
        }
        
        // 🔧 platform_center 使用底面的2D投影中心（XY平面，忽略Z）
        info.platform_center = Vec3d(
            bottom_face_center_x,       // 2D投影中心 X
            bottom_face_center_y,       // 2D投影中心 Y
            info.bottom_contact_point.z()  // 底面最低 Z
        );
        
        info.valid = true;
    } catch (const std::exception& e) {
        info.valid = false;
        BOOST_LOG_TRIVIAL(error) << "Exception caught: " << e.what();
    }
    
    return info;
}

// 🔧 改进版：基于模型精确对齐的brim偏移函数（支持多模型独立对齐）
static std::vector<BrimRegion3D> apply_model_aligned_brim_offset(
    const std::vector<BrimRegion3D>& brim_regions,
    const Print& print,
    double gantry_angle) {
    
    if (brim_regions.empty()) {
        return brim_regions;
    }
    
    // 🆕 第一步：为每个对象计算底面接触信息
    std::map<size_t, ObjectContactInfo> object_contact_map;  // key: object_id.id
    
    for (const PrintObject* print_object : print.objects()) {
        if (!print_object || !print_object->model_object()) {
            continue;
        }
        
        ObjectContactInfo info = calculate_object_contact_info(print_object, gantry_angle);
        if (info.valid) {
            object_contact_map[info.object_id.id] = info;
        }
    }
    
    if (object_contact_map.empty()) {
        return brim_regions;
    }
    
    // 🆕 第二步：按对象ID分组Brim区域
    std::map<size_t, std::vector<const BrimRegion3D*>> brim_by_object;
    for (const BrimRegion3D& region : brim_regions) {
        brim_by_object[region.object_id.id].push_back(&region);
    }
    
    // 🆕 第三步：为每个对象独立计算并应用偏移
    std::vector<BrimRegion3D> offset_regions;
    offset_regions.reserve(brim_regions.size());
    
    for (const auto& [obj_id, regions] : brim_by_object) {
        // 查找该对象的接触信息
        auto it = object_contact_map.find(obj_id);
        if (it == object_contact_map.end()) {
            // 没有接触信息，直接复制原始区域
            for (const BrimRegion3D* region : regions) {
                offset_regions.push_back(*region);
            }
            continue;
        }
        
        const ObjectContactInfo& contact_info = it->second;
        
        // for (std::vector<Vec3d>& hole : region->hole_points) {
        //     if (!hole.empty() && hole.front() != hole.back()) {
        //         hole.push_back(hole.front()); // 自动闭合
        //     }
        // }

        // 计算该对象所有Brim区域的孔洞最小Z值
        double min_z = std::numeric_limits<double>::max();
        double max_z = std::numeric_limits<double>::lowest();
        // bool has_holes = false;
        for (const BrimRegion3D* region : regions) {
            for (const std::vector<Vec3d>& hole : region->hole_points) {

        BOOST_LOG_TRIVIAL(warning) << "hole : region->hole_points";
                // has_holes = true;
                auto hole_copy = hole; // 复制以便修改
                if (!hole_copy.empty() && hole_copy.front() != hole_copy.back()) {
                    hole_copy.push_back(hole_copy.front()); // 自动闭合
                }
                for (const Vec3d& pt : hole_copy) {
                    min_z = std::min(min_z, pt.z());
                    max_z = std::max(max_z, pt.z());//这边
                }
            }
        }
        
        float              brim_offset;
        // double             flowWidth  ;
        float              brim_width ;

        for (const PrintObject* object : print.objects()) {
            if (!object || !object->model_object()) {
                continue;
            }
            brim_offset = object->config().brim_object_gap.value;
            // flowWidth   = print.brim_flow().scaled_spacing() * SCALING_FACTOR;
            brim_width  = object->config().brim_width.value;

            
        }
        BOOST_LOG_TRIVIAL(warning) << "brim_width = " << brim_width;
        BOOST_LOG_TRIVIAL(warning) << "brim_offset = " << brim_offset;
        BOOST_LOG_TRIVIAL(warning) << "brim total = " << (brim_width + brim_offset);


        // float              brim_offset = scale_(object->config().brim_object_gap.value);
        // double             flowWidth = print.brim_flow().scaled_spacing() * SCALING_FACTOR;
        // float              brim_width = scale_(floor(object->config().brim_width.value / flowWidth / 2) * flowWidth * 2);
        // 如果没有孔洞，使用外轮廓的最小Z值
        if (min_z == std::numeric_limits<double>::max()) {
            for (const BrimRegion3D* region : regions) {
                for (const Vec3d& pt : region->contour_points) {
                    min_z = std::min(min_z, pt.z());
                    max_z = std::max(max_z, pt.z());
                }
            }
            min_z = min_z /* +brim_width - 0.5 *//* brim_offset*2 */; // 提高到外轮廓上方
            // min_z = min_z +5; // 提高到外轮廓上方
        BOOST_LOG_TRIVIAL(warning) << "min_z-45.35: " << min_z;

        }
        double center_z = 0.5 * (min_z + max_z);
        BOOST_LOG_TRIVIAL(warning) 
            << "📊 min_z=" << min_z 
            << ", max_z=" << max_z 
            << ", center_z=" << center_z;
        
        // 🔧 改进：使用 Brim 孔洞的边界框中心（XY平面）
        // 与模型底面的bbox中心计算方式一致
        double brim_hole_min_x = std::numeric_limits<double>::max();
        double brim_hole_max_x = std::numeric_limits<double>::lowest();
        double brim_hole_min_y = std::numeric_limits<double>::max();
        double brim_hole_max_y = std::numeric_limits<double>::lowest();
        bool has_holes = false;
        
        for (const BrimRegion3D* region : regions) {
            for (const std::vector<Vec3d>& hole : region->hole_points) {
                for (const Vec3d& pt : hole) {
                    brim_hole_min_x = std::min(brim_hole_min_x, pt.x());
                    brim_hole_max_x = std::max(brim_hole_max_x, pt.x());
                    brim_hole_min_y = std::min(brim_hole_min_y, pt.y());
                    brim_hole_max_y = std::max(brim_hole_max_y, pt.y());
                    has_holes = true;
                }
            }
        }
        
        // 计算bbox中心
        double brim_bbox_center_x, brim_bbox_center_y;
        if (has_holes) {
            brim_bbox_center_x = (brim_hole_min_x + brim_hole_max_x) * 0.5;
            brim_bbox_center_y = (brim_hole_min_y + brim_hole_max_y) * 0.5;
        } else {
            // 没有孔洞，使用外轮廓的bbox中心
            double brim_contour_min_x = std::numeric_limits<double>::max();
            double brim_contour_max_x = std::numeric_limits<double>::lowest();
            double brim_contour_min_y = std::numeric_limits<double>::max();
            double brim_contour_max_y = std::numeric_limits<double>::lowest();
            
            for (const BrimRegion3D* region : regions) {
                for (const Vec3d& pt : region->contour_points) {
                    brim_contour_min_x = std::min(brim_contour_min_x, pt.x());
                    brim_contour_max_x = std::max(brim_contour_max_x, pt.x());
                    brim_contour_min_y = std::min(brim_contour_min_y, pt.y());
                    brim_contour_max_y = std::max(brim_contour_max_y, pt.y());
                }
            }
            
            brim_bbox_center_x = (brim_contour_min_x + brim_contour_max_x) * 0.5;
            brim_bbox_center_y = (brim_contour_min_y + brim_contour_max_y) * 0.5;
        }
        
        // 🔧 核心对齐逻辑：底面边界框中心对齐
        // 两者都使用底面顶点的bbox中心，正确处理凹陷底面
        double x_offset = contact_info.platform_center.x() - brim_bbox_center_x;
        double y_offset = contact_info.platform_center.y() - brim_bbox_center_y;
        double z_offset = 0.0;
        // if(!has_holes)
        //     z_offset = contact_info.bottom_contact_point.z() - center_z;
        // else
        //     z_offset = contact_info.bottom_contact_point_min.z() - min_z;
        if (!has_holes) {
            z_offset = contact_info.bottom_contact_point.z() - center_z;
            BOOST_LOG_TRIVIAL(warning) 
                << "🟢 Condition: no holes"
                << " | bottom_contact_point.z=" << contact_info.bottom_contact_point.z()
                << " | center_z=" << center_z
                << " | z_offset=" << z_offset;
        } else {
            // z_offset = contact_info.bottom_contact_point_min.z() - min_z;
            z_offset = contact_info.bottom_contact_point.z() - center_z;
            BOOST_LOG_TRIVIAL(warning) 
                << "🔵 Condition: has holes"
                << " | bottom_contact_point_min.z=" << contact_info.bottom_contact_point_min.z()
                << " | min_z=" << min_z
                << " | center_z=" << center_z
                << " | z_offset=" << z_offset;
        }
        // double z_offset = contact_info.bottom_contact_point.z() - min_z;
        BOOST_LOG_TRIVIAL(warning) << "bottom_contact_point.z(): " << contact_info.bottom_contact_point.z();
        BOOST_LOG_TRIVIAL(warning) << "min_z: " << min_z;
        BOOST_LOG_TRIVIAL(warning) << "z_offset: " << z_offset;

        
        // 应用偏移到该对象的所有Brim区域
        for (const BrimRegion3D* region : regions) {
            BrimRegion3D offset_region(region->object_id, region->region_index, region->is_support_brim);
            
            // 应用偏移到外轮廓点
            offset_region.contour_points.reserve(region->contour_points.size());
            for (const Vec3d& pt : region->contour_points) {
                offset_region.contour_points.push_back(Vec3d(
                    pt.x() + x_offset,
                    pt.y() + y_offset,
                    pt.z() + z_offset
                ));
            }
            
            // 应用偏移到孔洞点
            offset_region.hole_points.reserve(region->hole_points.size());
            for (const std::vector<Vec3d>& hole : region->hole_points) {
                std::vector<Vec3d> offset_hole;
                offset_hole.reserve(hole.size());
                for (const Vec3d& pt : hole) {
                    offset_hole.push_back(Vec3d(
                        pt.x() + x_offset,
                        pt.y() + y_offset,
                        pt.z() + z_offset
                    ));
                }
                offset_region.hole_points.push_back(std::move(offset_hole));
            }
            
            offset_regions.push_back(std::move(offset_region));
        }
    }
    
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

    return point_count > 0 ? y_sum / point_count : 0.0;
}

// 前向声明
static void add_horizontal_lines_to_layer(Layer* layer, const std::vector<Line>& lines, const Print& print);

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
        return;
    }
    
    // 🔧 修复：先清空所有层的垂直brim路径，避免叠加
    BOOST_LOG_TRIVIAL(info) << "🧹 Clearing existing vertical brim paths to prevent accumulation";
    for (Layer* layer : print_object->layers()) {
        if (layer) {
            // 使用ExtrusionEntityCollection的clear()方法正确释放内存
            layer->vertical_brim_paths.clear();
        }
    }

    // 🆕 方案4：生成独立的额外垂直brim（不属于任何Layer）
    coordf_t brim_extension_distance = 5.0;  // 向下扩展5mm
    coordf_t layer_height = print_object->config().layer_height.value;

    // 获取模型的最小z（第一层的slice_z）
    coordf_t model_min_z = print_object->layers().empty() ? 0 : print_object->layers().front()->slice_z;

    // 计算额外brim的z范围
    coordf_t extra_brim_z_min = model_min_z - brim_extension_distance;
    coordf_t extra_brim_z_max = model_min_z;

    BOOST_LOG_TRIVIAL(warning) << "🆕 Generating extra vertical brim below model: z_range=["
                              << extra_brim_z_min << ", " << extra_brim_z_max << "], model_min_z=" << model_min_z;

    // 获取brim的挤出参数
    Flow brim_flow = print_object->print()->brim_flow();
    double extrusion_width = brim_flow.width();
    double mm3_per_mm = brim_flow.mm3_per_mm();

    // 清空之前的额外brim
    print_object->extra_vertical_brim_by_z().clear();

    // 生成额外brim的填充线（每隔layer_height一层）
    size_t extra_brim_lines = 0;
    for (coordf_t z = extra_brim_z_min + 0.5 * layer_height; z < extra_brim_z_max; z += layer_height) {
        std::vector<Line> horizontal_lines = calculate_horizontal_fill_lines(
            transformed_brim_regions,
            z,
            0.4  // 填充间距
        );

        if (!horizontal_lines.empty()) {
            // 🆕 将额外的brim线添加到对应Z坐标的集合中
            ExtrusionEntityCollection& brim_at_z = print_object->extra_vertical_brim_by_z()[z];

            for (const Line& line : horizontal_lines) {
                ExtrusionPath path;
                path.polyline.points = {line.a, line.b};
                path.set_extrusion_role(erBrim);
                path.width = extrusion_width;
                path.height = layer_height;
                path.mm3_per_mm = mm3_per_mm;

                brim_at_z.entities.emplace_back(new ExtrusionPath(std::move(path)));
            }

            extra_brim_lines += horizontal_lines.size();

            BOOST_LOG_TRIVIAL(warning) << "🔍 Extra brim at Z=" << z
                                      << ": generated " << horizontal_lines.size() << " lines";
        }
    }

    BOOST_LOG_TRIVIAL(warning) << "✅ Generated " << extra_brim_lines << " extra vertical brim lines (independent of layers)";

    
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
            // 转换为ExtrusionPath并添加到层（使用调整后的flow）
            add_horizontal_lines_to_layer(layer, horizontal_lines, *print_object->print());
            total_lines_generated += horizontal_lines.size();
            
            BOOST_LOG_TRIVIAL(debug) << "Layer " << layer_id << " (Z=" << layer_z 
                                    << "): added " << horizontal_lines.size() << " vertical brim lines";
        }
    }
    
    BOOST_LOG_TRIVIAL(info) << "✅ Generated " << total_lines_generated 
                           << " total vertical brim lines across all layers";
}

// 将横向线段添加到层（使用调整后的flow）
static void add_horizontal_lines_to_layer(Layer* layer, const std::vector<Line>& lines, const Print& print) {
    if (!layer || lines.empty()) {
        return;
    }
    
    // 获取brim的挤出参数
    const PrintObject* print_object = layer->object();
    if (!print_object) {
        return;
    }
    
    // 🔧 使用调整后的brim flow（会应用brim_flow_ratio）
    Flow brim_flow = print.brim_flow();
    double extrusion_width = brim_flow.width();
    double layer_height = layer->height;
    double mm3_per_mm = brim_flow.mm3_per_mm();
    
    BOOST_LOG_TRIVIAL(debug) << "Belt printer vertical brim flow - width: " << extrusion_width 
                            << ", mm3_per_mm: " << mm3_per_mm << ", height: " << layer_height;
    
    // 为每条线段创建ExtrusionPath并直接添加到layer的vertical_brim_paths
    for (const Line& line : lines) {
        ExtrusionPath* path = new ExtrusionPath();
        path->polyline.points = {line.a, line.b};
        path->set_extrusion_role(erBrim);  // 使用brim角色
        path->width = extrusion_width;
        path->height = layer_height;
        path->mm3_per_mm = mm3_per_mm;  // 🔧 使用调整后的流量
        
        // 🆕 直接添加到layer的垂直brim路径集合
        layer->vertical_brim_paths.entities.push_back(path);
        
        BOOST_LOG_TRIVIAL(debug) << "Added vertical brim extrusion path to layer " << layer->id() 
                                << ": width=" << path->width << ", height=" << path->height
                                << ", mm3_per_mm=" << path->mm3_per_mm
                                << ", from (" << unscale_(line.a.x()) << "," << unscale_(line.a.y()) 
                                << ") to (" << unscale_(line.b.x()) << "," << unscale_(line.b.y()) << ")";
    }
    

}



// 🔧 Vec3d → Polygon（投影到 XZ 平面）
Polygon to_Polygon_XZ(const std::vector<Vec3d>& pts) {
    Polygon poly;
    for (const Vec3d& p : pts) {
        poly.points.emplace_back(p.x(), p.z());
    }
    return poly;
}

// 🔧 Polygon → Vec3d（从 XZ 平面回转，y 固定为 0.0）
std::vector<Vec3d> to_Vec3d_XZ(const Polygon& poly, double fixed_y = 0.0) {
    std::vector<Vec3d> pts;
    for (const Point& p : poly.points) {
        pts.emplace_back(p(0), fixed_y, p(1));
    }
    return pts;
}


// 为带式打印机生成和处理brim数据
void BeltPrinterHelper::generate_belt_printer_brim(
    const std::map<ObjectID, ExPolygons>& brimAreaMap,
    const std::map<ObjectID, ExPolygons>& supportBrimAreaMap,
    const Print& print)
{
    try {
        // 🔧 第一步：使用结构化方法收集所有brim区域数据
        std::vector<BrimRegion3D> original_brim_regions = convert_expolygons_to_structured_3d(
            brimAreaMap, supportBrimAreaMap, 0.0);
        
        if (original_brim_regions.empty()) {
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
        

        
        // 🔧 计算并显示原始brim的中心点信息
        Vec3d original_centroid = calculate_brim_regions_centroid(original_brim_regions);
        BOOST_LOG_TRIVIAL(info) << "📍 Original brim centroid: (" 
                               << original_centroid.x() << ", " << original_centroid.y() << ", " << original_centroid.z() << ")";
        
        // 第二步：获取belt printer变换矩阵并应用变换
        // 从print配置中获取gantry_angle
        double gantry_angle = 0.0;
        
        try {
            // 从print配置中获取实际的gantry_angle值
            gantry_angle = print.config().gantry_angle.value;
            BOOST_LOG_TRIVIAL(debug) << "Retrieved gantry_angle from print config: " << gantry_angle << "°";
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(warning) << "Failed to get gantry_angle from config, using default 0°: " << e.what();
            gantry_angle = 0.0; // 安全的默认值
        }
        
        if (needs_belt_transformation(gantry_angle)) {
            
            // 创建belt printer变换矩阵
            Transform3d belt_transform = create_belt_transform_matrix(gantry_angle);
            
            // 🔧 应用变换到结构化brim区域（使用中心化，与模型变换保持一致）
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
            
            // 🔧 应用对齐（使用统一的居中坐标系）
            transformed_brim_regions = apply_model_aligned_brim_offset(transformed_brim_regions, print, gantry_angle);
            
            // 🔧 验证：变换后仍然可以识别每个brim区域
            BOOST_LOG_TRIVIAL(info) << "✅ Verification: After transformation, we can still identify:";
            for (const BrimRegion3D& region : transformed_brim_regions) {
                BOOST_LOG_TRIVIAL(info) << "  - Object " << region.object_id.id 
                                       << " Region " << region.region_index 
                                       << " (" << (region.is_support_brim ? "Support" : "Normal") << " Brim): "
                                       << region.contour_points.size() << " contour points, "
                                       << region.hole_points.size() << " holes";
            }
            


            
            // 🆕 为每个PrintObject生成垂直brim（修复：只传入属于该对象的brim区域）
            for (const PrintObject* print_object : print.objects()) {
                if (print_object && !print_object->layers().empty()) {
                    // 🔧 修复：筛选出属于当前对象的brim区域
                    std::vector<BrimRegion3D> object_brim_regions;
                    ObjectID current_object_id = print_object->id();
                    
                    for (const BrimRegion3D& region : transformed_brim_regions) {
                        if (region.object_id.id == current_object_id.id) {
                            object_brim_regions.push_back(region);
                        }
                    }
                    
                    // 调用垂直brim生成函数（只传入该对象的brim）
                    generate_vertical_brim_for_layers(
                        object_brim_regions,  // ✅ 只传入当前对象的brim区域
                        const_cast<PrintObject*>(print_object)
                    );
                } else {
                    BOOST_LOG_TRIVIAL(warning) << "⚠️ Skipping PrintObject (null or no layers)";
                }
            }


            // ✅ 累积已处理的 Brim 区域（用于后续排斥）
            // ExPolygons accumulated_brim;

            // for (size_t obj_index = 0; obj_index < print.objects().size(); ++obj_index) {
            //     const PrintObject* print_object = print.objects()[obj_index];
            //     if (!print_object || print_object->layers().empty()) {
            //         BOOST_LOG_TRIVIAL(warning) << "⚠️ Skipping PrintObject (null or no layers)";
            //         continue;
            //     }
            
            //     ObjectID current_object_id = print_object->id();
            
            //     // ✅ 收集当前对象的 Brim 区域
            //     std::vector<BrimRegion3D> object_brim_regions;
            //     for (const BrimRegion3D& region : transformed_brim_regions) {
            //         if (region.object_id.id == current_object_id.id) {
            //             object_brim_regions.push_back(region);
            //         }
            //     }
            
            //     std::vector<BrimRegion3D> filtered_brim_regions;
            
            //     for (const BrimRegion3D& region : object_brim_regions) {
            //         ExPolygon poly;
            //         poly.contour = to_Polygon_XZ(region.contour_points);
            //         for (const auto& hole : region.hole_points) {
            //             poly.holes.push_back(to_Polygon_XZ(hole));
            //         }
                
            //         ExPolygons input = { poly };
                
            //         // ✅ 第一个对象不做排斥，直接保留
            //         ExPolygons result;
            //         if (obj_index == 0) {
            //             result = input;
            //         } else {
            //             result = diff_ex(input, accumulated_brim, ApplySafetyOffset::Yes);
            //         }
                
            //         for (const ExPolygon& f : result) {
            //             BrimRegion3D new_region(region.object_id, region.region_index, region.is_support_brim);
            //             new_region.contour_points = to_Vec3d_XZ(f.contour);
            //             for (const Polygon& h : f.holes) {
            //                 new_region.hole_points.push_back(to_Vec3d_XZ(h));
            //             }
            //             filtered_brim_regions.push_back(std::move(new_region));
            //             accumulated_brim.push_back(f); // ✅ 将当前保留区域加入累积排斥区域
            //         }
            //     }
            
            //     // ✅ 生成竖直 Brim（使用排斥后的区域）
            //     generate_vertical_brim_for_layers(
            //         filtered_brim_regions,
            //         const_cast<PrintObject*>(print_object)
            //     );
            // }

            
        } else {
            BOOST_LOG_TRIVIAL(info) << "ℹ️ No belt printer transformation needed (gantry_angle: " << gantry_angle << "°)";
        }
        
        BOOST_LOG_TRIVIAL(info) << "✅ Belt printer brim processing completed successfully";
        
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "❌ Error in belt printer brim processing: " << e.what();
    }
}

// Flow calculation helpers for belt printers
float BeltPrinterHelper::calculate_actual_layer_thickness(float adjusted_layer_height, double gantry_angle)
{
    // Input validation
    if (adjusted_layer_height <= 0 || !std::isfinite(adjusted_layer_height)) {
        throw Slic3r::InvalidArgument("Invalid adjusted layer height for belt printer flow calculation");
    }
    
    if (!std::isfinite(gantry_angle)) {
        throw Slic3r::InvalidArgument("Invalid gantry angle for belt printer flow calculation");
    }
    
    // For standard printers or invalid angles, return original height
    if (!should_apply_flow_correction(gantry_angle)) {
        return adjusted_layer_height;
    }
    
    // Calculate actual layer thickness: adjusted_height * cos(angle)
    const double angle_rad = Geometry::deg2rad(gantry_angle);
    const double cos_angle = std::cos(angle_rad);
    
    // Safety check for cos_angle
    if (cos_angle < 0.1) { // Avoid extreme angles
        return adjusted_layer_height;
    }
    
    const float calculated_height = adjusted_layer_height * float(cos_angle);
    
    // Validate result
    if (calculated_height > 0.001f && calculated_height < 10.0f && std::isfinite(calculated_height)) {
        return calculated_height;
    }
    
    // Fallback to original height if calculation failed
    return adjusted_layer_height;
}

bool BeltPrinterHelper::should_apply_flow_correction(double gantry_angle)
{
    // Check if gantry angle is valid and significant enough to require correction
    return std::isfinite(gantry_angle) && 
           std::abs(gantry_angle) > EPSILON && 
           std::abs(gantry_angle) <= 89.0;  // Reasonable range for belt printers
}

} // namespace Slic3r