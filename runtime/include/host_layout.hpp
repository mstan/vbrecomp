/* host_layout.hpp - the one output-geometry policy for every Virtual Boy
 * presenter: the CPU picture copy, the GPU raster blit, headless capture and
 * the vb-beetle oracle window all place their picture with this function, so
 * a screenshot or capture shows exactly what the window shows.
 *
 * Geometry comes from recomp-presentation-core (retro_presentation/layout.hpp):
 * adaptive fit keeps the picture's exact aspect, rounded to physical pixels;
 * integer fit snaps to whole multiples and falls back to a proportional
 * downscale when the drawable is smaller than one multiple. The engine only
 * chooses which policy applies. */
#pragma once

#include <retro_presentation/layout.hpp>

using VbHostLayout = retro::presentation::PresentationLayout;

inline VbHostLayout vb_host_layout(int drawable_width, int drawable_height,
                                   int picture_width, int picture_height,
                                   bool integer_scale) {
    return integer_scale
        ? retro::presentation::compute_integer_presentation_layout(
              drawable_width, drawable_height, picture_width, picture_height)
        : retro::presentation::compute_adaptive_presentation_layout(
              drawable_width, drawable_height, picture_width, picture_height);
}
