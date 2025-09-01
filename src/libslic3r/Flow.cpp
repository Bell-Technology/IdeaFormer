#include "Flow.hpp"
#include "I18N.hpp"
#include "Print.hpp"
#include "Geometry.hpp"
#include "BeltPrinterHelper.hpp"
#include <cmath>
#include <assert.h>

#include <boost/algorithm/string/predicate.hpp>
#include <boost/log/trivial.hpp>

// Mark string for localization and translate.
#define L(s) Slic3r::I18N::translate(s)

namespace Slic3r {

FlowErrorNegativeSpacing::FlowErrorNegativeSpacing() : 
	FlowError("Flow::spacing() produced negative spacing. Did you set some extrusion width too small?") {}

FlowErrorNegativeFlow::FlowErrorNegativeFlow() :
    FlowError("Flow::mm3_per_mm() produced negative flow. Did you set some extrusion width too small?") {}

// This static method returns a sane extrusion width default.
float Flow::auto_extrusion_width(FlowRole role, float nozzle_diameter)
{
    switch (role) {
    case frSupportMaterial:
    case frSupportMaterialInterface:
    case frSupportTransition:
    case frTopSolidInfill:
        return nozzle_diameter;
    default:
    case frExternalPerimeter:
    case frPerimeter:
    case frSolidInfill:
    case frInfill:
        return 1.125f * nozzle_diameter;
    }
}

// Used by the Flow::extrusion_width() funtion to provide hints to the user on default extrusion width values,
// and to provide reasonable values to the PlaceholderParser.
static inline FlowRole opt_key_to_flow_role(const std::string &opt_key)
{
 	if (opt_key == "inner_wall_line_width" || 
 		// or all the defaults:
 		opt_key == "line_width" || opt_key == "initial_layer_line_width")
        return frPerimeter;
    else if (opt_key == "outer_wall_line_width")
        return frExternalPerimeter;
    else if (opt_key == "sparse_infill_line_width")
        return frInfill;
    else if (opt_key == "internal_solid_infill_line_width")
        return frSolidInfill;
	else if (opt_key == "top_surface_line_width")
		return frTopSolidInfill;
	else if (opt_key == "support_line_width")
    	return frSupportMaterial;
    else 
    	throw Slic3r::RuntimeError("opt_key_to_flow_role: invalid argument");
};

static inline void throw_on_missing_variable(const std::string &opt_key, const char *dependent_opt_key) 
{
	throw FlowErrorMissingVariable((boost::format(L("Failed to calculate line width of %1%. Cannot get value of \"%2%\" ")) % opt_key % dependent_opt_key).str());
}

// Used to provide hints to the user on default extrusion width values, and to provide reasonable values to the PlaceholderParser.
double Flow::extrusion_width(const std::string& opt_key, const ConfigOptionFloatOrPercent* opt, const ConfigOptionResolver& config, const unsigned int first_printing_extruder)
{
	assert(opt != nullptr);

#if 0
// This is the logic used for skit / brim, but not for the rest of the 1st layer.
	if (opt->value == 0. && first_layer) {
		// The "initial_layer_line_width" was set to zero, try a substitute.
		opt = config.option<ConfigOptionFloatOrPercent>("inner_wall_line_width");
		if (opt == nullptr)
    		throw_on_missing_variable(opt_key, "inner_wall_line_width");
	}
#endif

	if (opt->value == 0.) {
		// The role specific extrusion width value was set to zero, try the role non-specific extrusion width.
		opt = config.option<ConfigOptionFloatOrPercent>("line_width");
		if (opt == nullptr)
    		throw_on_missing_variable(opt_key, "line_width");
	}

    auto opt_nozzle_diameters = config.option<ConfigOptionFloats>("nozzle_diameter");
    if (opt_nozzle_diameters == nullptr)
        throw_on_missing_variable(opt_key, "nozzle_diameter");

    if (opt->percent) {
		return opt->get_abs_value(float(opt_nozzle_diameters->get_at(first_printing_extruder)));
	}

	if (opt->value == 0.) {
        // If user left option to 0, calculate a sane default width.
        return auto_extrusion_width(opt_key_to_flow_role(opt_key), float(opt_nozzle_diameters->get_at(first_printing_extruder)));
    }

	return opt->value;
}

// Used to provide hints to the user on default extrusion width values, and to provide reasonable values to the PlaceholderParser.
double Flow::extrusion_width(const std::string& opt_key, const ConfigOptionResolver &config, const unsigned int first_printing_extruder)
{
    return extrusion_width(opt_key, config.option<ConfigOptionFloatOrPercent>(opt_key), config, first_printing_extruder);
}

// This constructor builds a Flow object from an extrusion width config setting
// and other context properties.
Flow Flow::new_from_config_width(FlowRole role, const ConfigOptionFloatOrPercent &width, float nozzle_diameter, float height)
{
    if (height <= 0)
        throw Slic3r::InvalidArgument("Invalid flow height supplied to new_from_config_width()");

    float w;
    if (!width.percent  && width.value <= 0.) {
        // If user left option to 0, calculate a sane default width.
        w = auto_extrusion_width(role, nozzle_diameter);
    } else {
        // If user set a manual value, use it.
      w = float(width.get_abs_value(nozzle_diameter));
    }
    
    return Flow(w, height, rounded_rectangle_extrusion_spacing(w, height), nozzle_diameter, false);
}

// Belt printer compatible version that adjusts layer height for correct flow calculation
// For 45° belt printers, the adjusted_layer_height (Z movement) needs to be converted back 
// to actual layer thickness for proper flow calculation
// Thread-safe implementation for use in parallel processing
Flow Flow::new_from_config_width_belt_printer(FlowRole role, const ConfigOptionFloatOrPercent &width, 
    float nozzle_diameter, float adjusted_layer_height, double gantry_angle)
{
    // Use optimized helper method for layer thickness calculation
    float actual_layer_height = BeltPrinterHelper::calculate_actual_layer_thickness(adjusted_layer_height, gantry_angle);

    float w;
    if (!width.percent && width.value <= 0.) {
        // If user left option to 0, calculate a sane default width.
        w = auto_extrusion_width(role, nozzle_diameter);
    } else {
        // If user set a manual value, use it.
        w = float(width.get_abs_value(nozzle_diameter));
    }
    
    // Final safety checks before creating Flow object
    if (w <= 0 || !std::isfinite(w)) {
        throw Slic3r::InvalidArgument("Invalid flow width calculated in new_from_config_width_belt_printer()");
    }
    if (actual_layer_height <= 0 || !std::isfinite(actual_layer_height)) {
        throw Slic3r::InvalidArgument("Invalid actual layer height calculated in new_from_config_width_belt_printer()");
    }
    if (nozzle_diameter <= 0 || !std::isfinite(nozzle_diameter)) {
        throw Slic3r::InvalidArgument("Invalid nozzle diameter in new_from_config_width_belt_printer()");
    }
    
    // Thread-safe Flow object creation
    try {
        const float spacing = rounded_rectangle_extrusion_spacing(w, actual_layer_height);
        if (spacing <= 0 || !std::isfinite(spacing)) {
            throw Slic3r::InvalidArgument("Invalid spacing calculated in new_from_config_width_belt_printer()");
        }
        
        // Create Flow object with validated parameters
        return Flow(w, actual_layer_height, spacing, nozzle_diameter, false);
    } catch (const FlowErrorNegativeSpacing&) {
        // Handle specific Flow errors gracefully in multi-threaded environment
        throw Slic3r::InvalidArgument("Negative spacing in belt printer flow calculation");
    } catch (const std::exception& e) {
        // Reduce error logging in multi-threaded environment
        // BOOST_LOG_TRIVIAL(error) << "Error creating Flow object in new_from_config_width_belt_printer(): " << e.what();
        throw;
    }
}

// Adjust extrusion flow for new extrusion line spacing, maintaining the old spacing between extrusions.
Flow Flow::with_spacing(float new_spacing) const
{
    Flow out = *this;
    if (m_bridge) {
        // Diameter of the rounded extrusion.
        assert(m_width == m_height);
        float gap          = m_spacing - m_width;
        auto  new_diameter = new_spacing - gap;
        out.m_width        = out.m_height = new_diameter;
    } else {
        assert(m_width >= m_height);
        out.m_width += new_spacing - m_spacing;
        if (out.m_width < out.m_height)
            throw Slic3r::InvalidArgument(L("Invalid spacing supplied to Flow::with_spacing(), check your layer height and extrusion width"));
    }
    out.m_spacing = new_spacing;
    return out;
}

// Adjust the width / height of a rounded extrusion model to reach the prescribed cross section area while maintaining extrusion spacing.
Flow Flow::with_cross_section(float area_new) const
{
    assert(! m_bridge);
    assert(m_width >= m_height);

    // Thread-safe validation for belt printer compatibility
    if (m_height <= 0 || !std::isfinite(m_height)) {
        throw Slic3r::InvalidArgument("Invalid height in Flow::with_cross_section()");
    }
    if (m_spacing <= 0 || !std::isfinite(m_spacing)) {
        throw Slic3r::InvalidArgument("Invalid spacing in Flow::with_cross_section()");
    }
    if (area_new <= 0 || !std::isfinite(area_new)) {
        throw Slic3r::InvalidArgument("Invalid area_new in Flow::with_cross_section()");
    }

    // Adjust for bridge_flow, maintain the extrusion spacing.
    float area = this->mm3_per_mm();
    if (!std::isfinite(area) || area <= 0) {
        throw Slic3r::InvalidArgument("Invalid area calculated in Flow::with_cross_section()");
    }
    
    if (area_new > area + EPSILON) {
        // Increasing the flow rate.
        // Add safety check to prevent division by zero or very small numbers
        if (m_height < 0.001f) {
            throw Slic3r::InvalidArgument("Height too small for flow calculation in with_cross_section()");
        }
        
        float new_full_spacing = area_new / m_height;
        if (!std::isfinite(new_full_spacing)) {
            throw Slic3r::InvalidArgument("Invalid new_full_spacing calculated in Flow::with_cross_section()");
        }
        
        if (new_full_spacing > m_spacing) {
            // Filling up the spacing without an air gap. Grow the extrusion in height.
            if (m_spacing < 0.001f) {
                throw Slic3r::InvalidArgument("Spacing too small for flow calculation in with_cross_section()");
            }
            
            float height = area_new / m_spacing;
            if (!std::isfinite(height) || height <= 0) {
                throw Slic3r::InvalidArgument("Invalid height calculated in Flow::with_cross_section()");
            }
            
            float width = rounded_rectangle_extrusion_width_from_spacing(m_spacing, height);
            if (!std::isfinite(width) || width <= 0) {
                throw Slic3r::InvalidArgument("Invalid width calculated in Flow::with_cross_section()");
            }
            
            return Flow(width, height, m_spacing, m_nozzle_diameter, false);
        } else {
            float width = rounded_rectangle_extrusion_width_from_spacing(area / m_height, m_height);
            if (!std::isfinite(width) || width <= 0) {
                throw Slic3r::InvalidArgument("Invalid width calculated in Flow::with_cross_section()");
            }
            return this->with_width(width);
        }
    } else if (area_new < area - EPSILON) {
        // Decreasing the flow rate.
        if (m_height < 0.001f) {
            throw Slic3r::InvalidArgument("Height too small for flow calculation in with_cross_section()");
        }
        
        float width_new = m_width - (area - area_new) / m_height;
        if (!std::isfinite(width_new) || width_new <= 0) {
            throw Slic3r::InvalidArgument("Invalid width_new calculated in Flow::with_cross_section()");
        }
        
        if (width_new > m_height) {
            // Shrink the extrusion width.
            return this->with_width(width_new);
        } else {
            // Create a rounded extrusion.
            if (area_new < 0) {
                throw Slic3r::InvalidArgument("Negative area_new in Flow::with_cross_section()");
            }
            
            auto dmr = float(sqrt(area_new / M_PI));
            if (!std::isfinite(dmr) || dmr <= 0) {
                throw Slic3r::InvalidArgument("Invalid dmr calculated in Flow::with_cross_section()");
            }
            
            return Flow(dmr, dmr, m_spacing, m_nozzle_diameter, false);
        }
    } else
        return *this;
}

float Flow::rounded_rectangle_extrusion_spacing(float width, float height)
{
    auto out = width - height * float(1. - 0.25 * PI);
    if (out <= 0.f)
        throw FlowErrorNegativeSpacing();
    return out;
}

float Flow::rounded_rectangle_extrusion_width_from_spacing(float spacing, float height)
{
    return float(spacing + height * (1. - 0.25 * PI));
}

float Flow::bridge_extrusion_spacing(float dmr)
{
    return dmr + BRIDGE_EXTRA_SPACING;
}

// This method returns extrusion volume per head move unit.
double Flow::mm3_per_mm() const
{
    float res = m_bridge ?
        // Area of a circle with dmr of this->width.
        float((m_width * m_width) * 0.25 * PI) :
        // Rectangle with semicircles at the ends. ~ h (w - 0.215 h)
        float(m_height * (m_width - m_height * (1. - 0.25 * PI)));
    //assert(res > 0.);
	if (res <= 0.)
		throw FlowErrorNegativeFlow();
    return res;
}

Flow support_material_flow(const PrintObject *object, float layer_height)
{
    if (!object) {
        throw Slic3r::InvalidArgument("Null PrintObject pointer in support_material_flow()");
    }
    if (!object->print()) {
        throw Slic3r::InvalidArgument("Null Print pointer in support_material_flow()");
    }
    const PrintConfig &print_config = object->print()->config();
    double gantry_angle = print_config.gantry_angle.value;
    float effective_layer_height = (layer_height > 0.f) ? layer_height : float(object->config().layer_height.value);
    
    // Check if this is a belt printer that needs flow correction
    if (std::abs(gantry_angle) > EPSILON) {
        return Flow::new_from_config_width_belt_printer(
            frSupportMaterial,
            (object->config().support_line_width.value > 0) ? object->config().support_line_width : object->config().line_width,
            float(print_config.nozzle_diameter.get_at(object->config().support_filament-1)),
            effective_layer_height,
            gantry_angle);
    } else {
        return Flow::new_from_config_width(
            frSupportMaterial,
            (object->config().support_line_width.value > 0) ? object->config().support_line_width : object->config().line_width,
            float(print_config.nozzle_diameter.get_at(object->config().support_filament-1)),
            effective_layer_height);
    }
}
//BBS
Flow support_transition_flow(const PrintObject* object)
{
    if (!object) {
        throw Slic3r::InvalidArgument("Null PrintObject pointer in support_transition_flow()");
    }
    if (!object->print()) {
        throw Slic3r::InvalidArgument("Null Print pointer in support_transition_flow()");
    }
    //BBS: support transition of tree support is bridge flow
    float dmr = float(object->print()->config().nozzle_diameter.get_at(object->config().support_filament - 1));
    return Flow::bridging_flow(dmr, dmr);
}

Flow support_material_1st_layer_flow(const PrintObject *object, float layer_height)
{
    if (!object) {
        throw Slic3r::InvalidArgument("Null PrintObject pointer in support_material_1st_layer_flow()");
    }
    if (!object->print()) {
        throw Slic3r::InvalidArgument("Null Print pointer in support_material_1st_layer_flow()");
    }
    const PrintConfig &print_config = object->print()->config();
    double gantry_angle = print_config.gantry_angle.value;
    const auto &width = (print_config.initial_layer_line_width.value > 0) ? print_config.initial_layer_line_width : object->config().support_line_width;
    float effective_layer_height = (layer_height > 0.f) ? layer_height : float(print_config.initial_layer_print_height.value);
    
    // Check if this is a belt printer that needs flow correction
    if (std::abs(gantry_angle) > EPSILON) {
        return Flow::new_from_config_width_belt_printer(
            frSupportMaterial,
            (width.value > 0) ? width : object->config().line_width,
            float(print_config.nozzle_diameter.get_at(object->config().support_filament-1)),
            effective_layer_height,
            gantry_angle);
    } else {
        return Flow::new_from_config_width(
            frSupportMaterial,
            (width.value > 0) ? width : object->config().line_width,
            float(print_config.nozzle_diameter.get_at(object->config().support_filament-1)),
            effective_layer_height);
    }
}

Flow support_material_interface_flow(const PrintObject *object, float layer_height)
{
    if (!object) {
        throw Slic3r::InvalidArgument("Null PrintObject pointer in support_material_interface_flow()");
    }
    if (!object->print()) {
        throw Slic3r::InvalidArgument("Null Print pointer in support_material_interface_flow()");
    }
    const PrintConfig &print_config = object->print()->config();
    double gantry_angle = print_config.gantry_angle.value;
    float effective_layer_height = (layer_height > 0.f) ? layer_height : float(object->config().layer_height.value);
    
    // Check if this is a belt printer that needs flow correction
    if (std::abs(gantry_angle) > EPSILON) {
        return Flow::new_from_config_width_belt_printer(
            frSupportMaterialInterface,
            (object->config().support_line_width > 0) ? object->config().support_line_width : object->config().line_width,
            float(print_config.nozzle_diameter.get_at(object->config().support_interface_filament-1)),
            effective_layer_height,
            gantry_angle);
    } else {
        return Flow::new_from_config_width(
            frSupportMaterialInterface,
            (object->config().support_line_width > 0) ? object->config().support_line_width : object->config().line_width,
            float(print_config.nozzle_diameter.get_at(object->config().support_interface_filament-1)),
            effective_layer_height);
    }
}

}
