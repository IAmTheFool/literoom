// app/services/display_color.hpp: the open picture's color space, and the conversion it is shown with
//
// Every render that ends on the SCREEN asks displayOutput() for its
// OutputTransform: the full render and its preview (PictureChain), the geometry job, the Before view
// (Viewport) and the Look pane's LUT previews. Renders that are READ rather than looked at (the mask
// pickers, the Color Range / Luminosity tints' source, Auto) and the export pass no transform: they stay
// in the picture's own space.
//
//   ensureColorTag(e)        reads the file's tag and profile once per opened picture
//   currentProfileOf(e)      the space the editor takes the pixels to be ("Interpret as", else the file)
//   displayTransformOf(e)    that space -> the display's, cached in e.display (built in about 1 ms)
//   displayOutput(e)         the OutputTransform for a screen render (the conversion + the dither flag)
//
//   lutSpaceOf(e)            the picture's space <-> sRGB for the LUT stage (cached; not tied to the display)
//
// UI thread only, like `state`. What is handed to a worker is the shared_ptr to an immutable Transform,
// so the job never reads `state`.
#pragma once

#include <memory> // std::shared_ptr, std::make_shared

#include "engine/color/cms.hpp"                // cms::build, cms::Transform
#include "engine/color/lut_space.hpp"          // LutSpace, makeLutSpace
#include "engine/color/color_assign.hpp"       // effectiveProfile
#include "engine/io/color_tag.hpp"             // color_tag::colorTagOf
#include "engine/io/virtual_copy.hpp"          // vcImageOf
#include "engine/render/output_transform.hpp"  // OutputTransform
#include "app/state/editor_state.hpp"          // EditorState

// What the open file says its color space is: read once per opened picture (imageSerial), the tag for
// the Info pane and the profile as numbers.
inline const color_tag::ColorTag &ensureColorTag(EditorState &e) {
  if (e.photo.colorTagSerial != e.imageSerial) {
    e.photo.colorTagSerial = e.imageSerial;
    e.photo.colorTag = color_tag::ColorTag{};
    e.photo.fileProfile = color::ColorProfile{};
    if (!e.imagePath.empty())
      e.photo.colorTag = color_tag::colorTagOf(vcImageOf(e.imagePath), &e.photo.fileProfile);
  }
  return e.photo.colorTag;
}

// The user's choice if there is one, else what the file says (sRGB when that can't be read).
inline color::ColorProfile currentProfileOf(EditorState &e) {
  ensureColorTag(e);
  return color::effectiveProfile(e.photo.fileProfile, e.photo.assign);
}

// The open picture's conversion to the display. Never null; an identity for an sRGB picture on an sRGB
// display (nothing changes for it), and an identity with ok = false if the target can't be
// converted to.
inline std::shared_ptr<const cms::Transform> displayTransformOf(EditorState &e) {
  DisplayColorState &d = e.display;
  ensureColorTag(e);
  if (!d.transform || d.forSerial != e.imageSerial || d.forAssign != e.photo.assign ||
      d.forTarget != d.targetVersion) {
    d.transform = std::make_shared<const cms::Transform>(cms::build(currentProfileOf(e).space, d.target));
    d.forSerial = e.imageSerial;
    d.forAssign = e.photo.assign;
    d.forTarget = d.targetVersion;
    ++d.builds;
  }
  return d.transform;
}

// The open picture's LutSpace: how the LUT stage takes its pixels to sRGB and back (empty for an sRGB
// picture, which changes nothing for it). Every render that applies the picture's LUT passes it to
// buildRenderParams: the screen (PictureChain), the Look pane's previews and the pickers' source. Cached
// per picture and "Interpret as"; it does not follow the display's target.
inline LutSpace lutSpaceOf(EditorState &e) {
  DisplayColorState &d = e.display;
  ensureColorTag(e);
  if (d.lutForSerial != e.imageSerial || d.lutForAssign != e.photo.assign) {
    d.lutSpace = makeLutSpace(currentProfileOf(e).space);
    d.lutForSerial = e.imageSerial;
    d.lutForAssign = e.photo.assign;
  }
  return d.lutSpace;
}

// The same for code that only has a const state (the mask pickers and tints, which read the picture).
// The screen render has built it by then; if it has not been built for this picture yet, it is empty.
inline LutSpace lutSpaceCached(const EditorState &e) {
  const DisplayColorState &d = e.display;
  return d.lutForSerial == e.imageSerial && d.lutForAssign == e.photo.assign ? d.lutSpace : LutSpace{};
}

// What a screen render of the open picture passes to renderToDisplay.
inline OutputTransform displayOutput(EditorState &e) {
  OutputTransform ot;
  ot.cms = displayTransformOf(e);
  ot.dither = e.display.dither;
  DisplayColorState &d = e.display;
  if (d.proof != color::ExportSpace::KeepSource) {
    if (d.proofFor != d.builds || !d.proofTransform) {
      const color::ColorSpace space = color::makeSpace(color::exportKnown(d.proof));
      d.proofTransform = std::make_shared<const cms::Transform>(cms::build(currentProfileOf(e).space, space));
      d.proofToTarget = std::make_shared<const cms::Transform>(cms::build(space, d.target));
      d.proofFor = d.builds;
    }
    if (d.proofTransform->ok) { // else: show the picture unproofed
      ot.proof = d.proofTransform;
      ot.cms = d.proofToTarget;
      ot.gamutWarning = d.gamutWarning;
    }
  }
  return ot;
}
