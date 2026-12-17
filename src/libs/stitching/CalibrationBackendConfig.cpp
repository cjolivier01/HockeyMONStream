#include "hstream/src/libs/stitching/CalibrationBackendConfig.h"

#include <cmath>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/StatusMacros.h"

namespace hm::stitching {
bool RestoreCalibrationBackendChoices(YAML::Node& config) {
  const bool provider = stitching::restore_generated_control_point_execution_provider(config);
  const bool selection = stitching::restore_generated_control_point_selection(config);
  const bool resolution = stitching::restore_generated_control_point_resolution(config);
  const bool filtering = stitching::restore_generated_control_point_filtering(config);
  const bool rink = stitching::restore_generated_stitch_rink_context(config);
  const bool mask_time = stitching::restore_generated_rink_mask_frame_time(config);
  return stitching::restore_generated_stitching_backend_choices(config) || selection || provider || resolution ||
      filtering || rink || mask_time;
}

absl::StatusOr<std::optional<StitchingBackendChoices>> PrepareCalibrationBackendChoices(
    YAML::Node& effective,
    const YAML::Node& lower,
    YAML::Node& game,
    const YAML::Node& persisted,
    const config::LeafRanks& ranks,
    bool restored_generated,
    bool reserve_generation) {
  const auto explicit_value_rank = [&](const std::string& key) {
    const auto it = ranks.find(key);
    return it == ranks.end() ? -1 : it->second;
  };
  const auto canonical_matcher = [](const YAML::Node& root) -> absl::StatusOr<std::string> {
    const auto node = get_node(root, "stitching.control_point_matcher");
    if (node.has_value() && !node->IsScalar()) {
      return absl::InvalidArgumentError("stitching.control_point_matcher must be a scalar value");
    }
    stitching::ControlPointMatcher matcher;
    HM_ASSIGN_OR_RETURN(
        matcher, stitching::ParseControlPointMatcher(node.has_value() ? node->as<std::string>() : std::string()));
    return std::string(stitching::ControlPointMatcherName(matcher));
  };
  const auto canonical_backend = [](const YAML::Node& root) -> absl::StatusOr<std::string> {
    const auto node = get_node(root, "stitching.mapping_backend");
    if (!node.has_value()) {
      return std::string(stitching::MappingBackendName(stitching::MappingBackend::kNona));
    }
    if (node.has_value() && !node->IsScalar()) {
      return absl::InvalidArgumentError("stitching.mapping_backend must be a scalar value");
    }
    stitching::MappingBackend backend;
    HM_ASSIGN_OR_RETURN(backend, stitching::ParseMappingBackend(node->as<std::string>()));
    return std::string(stitching::MappingBackendName(backend));
  };
  const auto canonical_autooptimizer = [](const YAML::Node& root) -> absl::StatusOr<bool> {
    const auto node = get_node(root, "stitching.run_autooptimizer");
    if (!node.has_value())
      return true;
    if (!node->IsScalar())
      return absl::InvalidArgumentError("stitching.run_autooptimizer must be a boolean scalar");
    try {
      return node->as<bool>();
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError(
          "stitching.run_autooptimizer must be true or false: " + std::string(error.what()));
    }
  };
  const auto canonical_projection = [](const YAML::Node& root) -> absl::StatusOr<std::string> {
    const auto node = get_node(root, "stitching.projection");
    if (node.has_value() && !node->IsScalar()) {
      return absl::InvalidArgumentError("stitching.projection must be a scalar value");
    }
    stitching::StitchProjection projection = stitching::StitchProjection::kGeneralPanini;
    HM_ASSIGN_OR_RETURN(
        projection, stitching::ParseStitchProjection(node.has_value() ? node->as<std::string>() : std::string()));
    return std::string(stitching::StitchProjectionName(projection));
  };

  std::string matcher_name;
  HM_ASSIGN_OR_RETURN(matcher_name, canonical_matcher(effective));
  std::string backend_name;
  HM_ASSIGN_OR_RETURN(backend_name, canonical_backend(effective));
  bool run_autooptimizer = true;
  HM_ASSIGN_OR_RETURN(run_autooptimizer, canonical_autooptimizer(effective));
  std::string projection_name;
  HM_ASSIGN_OR_RETURN(projection_name, canonical_projection(effective));
  stitching::ControlPointMatcher matcher;
  HM_ASSIGN_OR_RETURN(matcher, stitching::ParseControlPointMatcher(matcher_name));
  stitching::MappingBackend backend;
  HM_ASSIGN_OR_RETURN(backend, stitching::ParseMappingBackend(backend_name));
  stitching::StitchProjection projection;
  HM_ASSIGN_OR_RETURN(projection, stitching::ParseStitchProjection(projection_name));
  const auto configured_projection = get_node(effective, "stitching.projection");
  if (backend != stitching::MappingBackend::kNona &&
      (!configured_projection.has_value() ||
       explicit_value_rank("stitching.projection") < explicit_value_rank("stitching.mapping_backend"))) {
    projection = stitching::StitchProjection::kRectilinear;
    projection_name = stitching::StitchProjectionName(projection);
  }
  HM_RETURN_IF_ERROR(stitching::ValidateMappingBackendProjection(backend, projection));
  if (backend == stitching::MappingBackend::kNona && !run_autooptimizer) {
    return absl::InvalidArgumentError("The nona mapping backend requires stitching.run_autooptimizer=true");
  }

  const auto generated_matcher =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.control_point_matcher");
  const auto generated_backend =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.mapping_backend");
  const auto generated_autooptimizer =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.run_autooptimizer");
  const auto generated_projection =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.projection");
  const auto generated_projection_parameters =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.projection_parameters");
  const auto generated_projection_framing =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.projection_framing");
  const auto generated_previous_matcher =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.previous_control_point_matcher");
  const auto generated_previous_backend =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.previous_mapping_backend");
  const auto generated_previous_autooptimizer =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.previous_run_autooptimizer");
  const auto generated_previous_projection =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.previous_projection");
  const auto generated_previous_projection_parameters =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.previous_projection_parameters");
  const auto generated_previous_projection_framing =
      get_node(game, "hstream_ui.generated_stitching_backend_choices.previous_projection_framing");
  const auto generated_previous_generated_projection_parameters = get_node(
      game, "hstream_ui.generated_stitching_backend_choices.previous_generated_projection_parameters");
  const auto private_matcher = get_node(game, "stitching.control_point_matcher");
  const auto private_backend = get_node(game, "stitching.mapping_backend");
  const auto private_autooptimizer = get_node(game, "stitching.run_autooptimizer");
  const auto private_projection = get_node(game, "stitching.projection");
  const auto private_projection_framing_node = get_node(game, "stitching.projection_framing");
  const auto persisted_matcher = get_node(persisted, "stitching.control_point_matcher");
  const auto persisted_backend = get_node(persisted, "stitching.mapping_backend");
  const auto persisted_autooptimizer = get_node(persisted, "stitching.run_autooptimizer");
  const auto persisted_projection = get_node(persisted, "stitching.projection");
  const auto persisted_generated_matcher =
      get_node(persisted, "hstream_ui.generated_stitching_backend_choices.control_point_matcher");
  const auto persisted_generated_backend =
      get_node(persisted, "hstream_ui.generated_stitching_backend_choices.mapping_backend");
  const auto persisted_generated_autooptimizer =
      get_node(persisted, "hstream_ui.generated_stitching_backend_choices.run_autooptimizer");
  const auto persisted_generated_projection =
      get_node(persisted, "hstream_ui.generated_stitching_backend_choices.projection");
  const auto persisted_generated_projection_parameters =
      get_node(persisted, "hstream_ui.generated_stitching_backend_choices.projection_parameters");
  const auto persisted_generated_projection_framing =
      get_node(persisted, "hstream_ui.generated_stitching_backend_choices.projection_framing");
  const auto persisted_previous_matcher = get_node(
      persisted, "hstream_ui.generated_stitching_backend_choices.previous_control_point_matcher");
  const auto persisted_previous_backend =
      get_node(persisted, "hstream_ui.generated_stitching_backend_choices.previous_mapping_backend");
  const auto persisted_previous_autooptimizer =
      get_node(persisted, "hstream_ui.generated_stitching_backend_choices.previous_run_autooptimizer");
  const auto persisted_previous_projection =
      get_node(persisted, "hstream_ui.generated_stitching_backend_choices.previous_projection");
  const auto persisted_previous_projection_parameters = get_node(
      persisted, "hstream_ui.generated_stitching_backend_choices.previous_projection_parameters");
  const auto persisted_previous_projection_framing =
      get_node(persisted, "hstream_ui.generated_stitching_backend_choices.previous_projection_framing");
  const auto persisted_previous_generated_projection_parameters = get_node(
      persisted,
      "hstream_ui.generated_stitching_backend_choices.previous_generated_projection_parameters");
  const auto persisted_projection_framing = get_node(persisted, "stitching.projection_framing");
  const auto parsed_boolean = [](const std::optional<YAML::Node>& node) -> std::optional<bool> {
    if (!node.has_value() || !node->IsScalar())
      return std::nullopt;
    try {
      return node->as<bool>();
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const auto parsed_numeric_sequence = [](const std::optional<YAML::Node>& node) -> std::optional<std::vector<double>> {
    if (!node.has_value() || !node->IsSequence())
      return std::nullopt;
    try {
      std::vector<double> values;
      values.reserve(node->size());
      for (const YAML::Node& item : *node) {
        if (!item.IsScalar())
          return std::nullopt;
        const double value = item.as<double>();
        if (!std::isfinite(value))
          return std::nullopt;
        values.push_back(value);
      }
      return values;
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const auto configured_parameters =
      [](const YAML::Node& root,
         const std::optional<YAML::Node>& projection_node) -> std::optional<std::vector<double>> {
    if (!projection_node.has_value() || !projection_node->IsScalar())
      return std::nullopt;
    try {
      const auto projection = stitching::ParseStitchProjection(projection_node->as<std::string>());
      if (!projection.ok())
        return std::nullopt;
      auto parameters = stitching::read_stitch_projection_parameters(root, *projection);
      return parameters.ok() ? std::optional<std::vector<double>>(*parameters) : std::nullopt;
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const auto parsed_projection =
      [](const std::optional<YAML::Node>& node) -> std::optional<stitching::StitchProjection> {
    if (!node.has_value() || !node->IsScalar())
      return std::nullopt;
    try {
      const auto projection = stitching::ParseStitchProjection(node->as<std::string>());
      return projection.ok() ? std::optional<stitching::StitchProjection>(*projection) : std::nullopt;
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const auto parsed_framing =
      [](const std::optional<YAML::Node>& node) -> std::optional<stitching::StitchProjectionFraming> {
    if (!node.has_value() || !node->IsMap())
      return std::nullopt;
    YAML::Node wrapper(YAML::NodeType::Map);
    wrapper["stitching"]["projection_framing"] = YAML::Clone(*node);
    const auto framing = stitching::read_stitch_projection_framing(wrapper);
    return framing.ok() ? std::optional<stitching::StitchProjectionFraming>(*framing) : std::nullopt;
  };
  const auto parsed_matcher =
      [](const std::optional<YAML::Node>& node) -> std::optional<stitching::ControlPointMatcher> {
    if (!node.has_value() || !node->IsScalar())
      return std::nullopt;
    try {
      const auto matcher = stitching::ParseControlPointMatcher(node->as<std::string>());
      return matcher.ok() ? std::optional<stitching::ControlPointMatcher>(*matcher) : std::nullopt;
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const auto parsed_backend = [](const std::optional<YAML::Node>& node) -> std::optional<stitching::MappingBackend> {
    if (!node.has_value() || !node->IsScalar())
      return std::nullopt;
    try {
      const auto backend = stitching::ParseMappingBackend(node->as<std::string>());
      return backend.ok() ? std::optional<stitching::MappingBackend>(*backend) : std::nullopt;
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const std::optional<bool> generated_autooptimizer_value = parsed_boolean(generated_autooptimizer);
  const std::optional<bool> private_autooptimizer_value = parsed_boolean(private_autooptimizer);
  const std::optional<bool> persisted_autooptimizer_value = parsed_boolean(persisted_autooptimizer);
  const std::optional<bool> persisted_generated_autooptimizer_value = parsed_boolean(persisted_generated_autooptimizer);
  const std::optional<bool> persisted_previous_autooptimizer_value = parsed_boolean(persisted_previous_autooptimizer);
  const std::optional<std::vector<double>> generated_projection_parameter_values =
      parsed_numeric_sequence(generated_projection_parameters);
  const std::optional<std::vector<double>> private_projection_parameter_values =
      configured_parameters(game, private_projection);
  const std::optional<std::vector<double>> persisted_generated_projection_parameter_values =
      parsed_numeric_sequence(persisted_generated_projection_parameters);
  const std::optional<std::vector<double>> persisted_projection_parameter_values =
      configured_parameters(persisted, persisted_projection);
  const auto generated_projection_framing_value = parsed_framing(generated_projection_framing);
  const auto private_projection_framing_value = parsed_framing(private_projection_framing_node);
  const auto persisted_generated_projection_framing_value = parsed_framing(persisted_generated_projection_framing);
  const auto persisted_projection_framing_value = parsed_framing(persisted_projection_framing);
  const auto generated_projection_value = parsed_projection(generated_projection);
  const auto private_projection_value = parsed_projection(private_projection);
  const auto persisted_generated_projection_value = parsed_projection(persisted_generated_projection);
  const auto persisted_projection_value = parsed_projection(persisted_projection);
  const auto generated_matcher_value = parsed_matcher(generated_matcher);
  const auto private_matcher_value = parsed_matcher(private_matcher);
  const auto persisted_matcher_value = parsed_matcher(persisted_matcher);
  const auto persisted_generated_matcher_value = parsed_matcher(persisted_generated_matcher);
  const auto generated_backend_value = parsed_backend(generated_backend);
  const auto private_backend_value = parsed_backend(private_backend);
  const auto persisted_backend_value = parsed_backend(persisted_backend);
  const auto persisted_generated_backend_value = parsed_backend(persisted_generated_backend);
  const auto generated_previous_projection_value = generated_previous_projection.has_value()
      ? parsed_projection(generated_previous_projection)
      : generated_projection_value;
  const auto persisted_previous_projection_value = persisted_previous_projection.has_value()
      ? parsed_projection(persisted_previous_projection)
      : persisted_generated_projection_value;
  const auto metadata_parameters_valid = [&parsed_numeric_sequence](
                                             const std::optional<YAML::Node>& parameters,
                                             const std::optional<stitching::StitchProjection>& parameter_projection) {
    if (!parameters.has_value())
      return true;
    const auto values = parsed_numeric_sequence(parameters);
    return parameter_projection.has_value() && values.has_value() &&
        stitching::ValidateStitchProjectionParameters(*parameter_projection, *values).ok();
  };
  const auto previous_backend_tuple_valid = [&parsed_backend, &parsed_boolean, &parsed_projection](
                                                const std::optional<YAML::Node>& previous_backend_node,
                                                const std::optional<YAML::Node>& previous_projection_node,
                                                const std::optional<YAML::Node>& previous_autooptimizer_node) {
    const auto previous_backend_value = parsed_backend(previous_backend_node);
    const auto previous_projection_value = parsed_projection(previous_projection_node);
    const auto previous_autooptimizer_value = parsed_boolean(previous_autooptimizer_node);
    if ((previous_backend_node.has_value() && !previous_backend_value.has_value()) ||
        (previous_projection_node.has_value() && !previous_projection_value.has_value()) ||
        (previous_autooptimizer_node.has_value() && !previous_autooptimizer_value.has_value())) {
      return false;
    }
    if (!previous_backend_value.has_value())
      return true;
    std::optional<stitching::StitchProjection> effective_previous_projection = previous_projection_value;
    if (!effective_previous_projection.has_value() && *previous_backend_value != stitching::MappingBackend::kNona) {
      effective_previous_projection = stitching::StitchProjection::kRectilinear;
    }
    return (!effective_previous_projection.has_value() ||
            stitching::ValidateMappingBackendProjection(*previous_backend_value, *effective_previous_projection)
                .ok()) &&
        (*previous_backend_value != stitching::MappingBackend::kNona || !previous_autooptimizer_value.has_value() ||
         *previous_autooptimizer_value);
  };
  const bool generated_parameter_metadata_valid =
      metadata_parameters_valid(generated_previous_projection_parameters, generated_previous_projection_value) &&
      metadata_parameters_valid(generated_previous_generated_projection_parameters, generated_projection_value) &&
      (!generated_previous_matcher.has_value() || parsed_matcher(generated_previous_matcher).has_value()) &&
      (!generated_previous_backend.has_value() || parsed_backend(generated_previous_backend).has_value()) &&
      (!generated_previous_projection.has_value() || generated_previous_projection_value.has_value()) &&
      (!generated_previous_projection_framing.has_value() ||
       parsed_framing(generated_previous_projection_framing).has_value()) &&
      previous_backend_tuple_valid(
          generated_previous_backend, generated_previous_projection, generated_previous_autooptimizer);
  const bool persisted_parameter_metadata_valid =
      metadata_parameters_valid(persisted_previous_projection_parameters, persisted_previous_projection_value) &&
      metadata_parameters_valid(
          persisted_previous_generated_projection_parameters, persisted_generated_projection_value) &&
      (!persisted_previous_matcher.has_value() || parsed_matcher(persisted_previous_matcher).has_value()) &&
      (!persisted_previous_backend.has_value() || parsed_backend(persisted_previous_backend).has_value()) &&
      (!persisted_previous_projection.has_value() || persisted_previous_projection_value.has_value()) &&
      (!persisted_previous_projection_framing.has_value() ||
       parsed_framing(persisted_previous_projection_framing).has_value()) &&
      previous_backend_tuple_valid(
          persisted_previous_backend, persisted_previous_projection, persisted_previous_autooptimizer);
  const bool generated_parameters_match_private = !generated_projection_parameters.has_value() ||
      (generated_projection_parameter_values.has_value() && private_projection_parameter_values.has_value() &&
       *generated_projection_parameter_values == *private_projection_parameter_values);
  const bool persisted_generated_parameters_match = !persisted_generated_projection_parameters.has_value() ||
      (persisted_generated_projection_parameter_values.has_value() &&
       persisted_projection_parameter_values.has_value() &&
       *persisted_generated_projection_parameter_values == *persisted_projection_parameter_values);
  const bool generated_framing_matches_private = !generated_projection_framing.has_value() ||
      (generated_projection_framing_value.has_value() && private_projection_framing_value.has_value() &&
       *generated_projection_framing_value == *private_projection_framing_value &&
       generated_projection_framing_value->rotation_inherited == private_projection_framing_value->rotation_inherited);
  const bool persisted_generated_framing_matches = !persisted_generated_projection_framing.has_value() ||
      (persisted_generated_projection_framing_value.has_value() && persisted_projection_framing_value.has_value() &&
       *persisted_generated_projection_framing_value == *persisted_projection_framing_value &&
       persisted_generated_projection_framing_value->rotation_inherited ==
           persisted_projection_framing_value->rotation_inherited);
  const bool private_values_present = private_matcher_value.has_value() && private_backend_value.has_value() &&
      private_projection_value.has_value() && private_autooptimizer_value.has_value();
  const bool persisted_matcher_present = persisted_matcher.has_value() && persisted_matcher->IsScalar();
  const bool persisted_backend_present = persisted_backend.has_value() && persisted_backend->IsScalar();
  const bool persisted_projection_present = persisted_projection.has_value() && persisted_projection->IsScalar();
  const bool persisted_autooptimizer_present = persisted_autooptimizer_value.has_value();
  const bool persisted_generated_projection_matches =
      (!persisted_generated_projection.has_value() && !persisted_projection.has_value()) ||
      (persisted_generated_projection_value.has_value() && persisted_projection_value.has_value() &&
       *persisted_projection_value == *persisted_generated_projection_value);
  const bool persisted_generated_autooptimizer_matches = !persisted_generated_autooptimizer_value.has_value() ||
      (persisted_generated_autooptimizer_value.has_value() && persisted_autooptimizer_value.has_value() &&
       *persisted_generated_autooptimizer_value == *persisted_autooptimizer_value);
  // Older releases generated only subsets of the optimizer/projection fields.
  // Treat the matching mandatory matcher/backend pair plus every generated
  // optional field as one generated tuple so migrations do not preserve a
  // generated backend as user intent.
  const bool persisted_values_are_generated = persisted_generated_matcher_value.has_value() &&
      persisted_generated_backend_value.has_value() && persisted_matcher_value.has_value() &&
      persisted_backend_value.has_value() && *persisted_matcher_value == *persisted_generated_matcher_value &&
      *persisted_backend_value == *persisted_generated_backend_value && persisted_generated_autooptimizer_matches &&
      persisted_generated_projection_matches && persisted_generated_parameters_match &&
      persisted_generated_framing_matches && persisted_parameter_metadata_valid;
  const bool generated_private_values = generated_matcher_value.has_value() && generated_backend_value.has_value() &&
      generated_autooptimizer_value.has_value() && generated_projection.has_value() &&
      generated_projection->IsScalar() && private_values_present &&
      *private_matcher_value == *generated_matcher_value && *private_backend_value == *generated_backend_value &&
      private_projection_value.has_value() && generated_projection_value.has_value() &&
      *private_projection_value == *generated_projection_value &&
      *private_autooptimizer_value == *generated_autooptimizer_value && generated_parameters_match_private &&
      generated_framing_matches_private && generated_parameter_metadata_valid;
  // A failed publication can leave generated values in memory. Repeating the
  // save must retain explicit CLI choices instead of reverting them to baseline.
  const bool inherit_backend_choices = explicit_value_rank("stitching.control_point_matcher") < 3 &&
      explicit_value_rank("stitching.mapping_backend") < 3 && explicit_value_rank("stitching.projection") < 3 &&
      explicit_value_rank("stitching.run_autooptimizer") < 3 &&
      explicit_value_rank("stitching.projection_parameters." + projection_name) < 3 &&
      explicit_value_rank("stitching.projection_framing.auto_fov") < 3 &&
      explicit_value_rank("stitching.projection_framing.horizontal_fov") < 3 &&
      explicit_value_rank("stitching.projection_framing.auto_canvas") < 3 &&
      explicit_value_rank("stitching.projection_framing.auto_crop") < 3 &&
      explicit_value_rank("stitching.projection_framing.rotation_degrees") < 3 &&
      explicit_value_rank("stitching.projection_framing.crop") < 3;
  const bool effective_values_are_generated_private = inherit_backend_choices && generated_private_values &&
      *private_matcher_value == matcher && *private_backend_value == backend && private_projection_value.has_value() &&
      projection == *private_projection_value && run_autooptimizer == *private_autooptimizer_value;
  YAML::Node effective_backend_config = effective;
  if (effective_values_are_generated_private) {
    // Repeating a worker save must recover the original private intent as well
    // as inherited defaults, just as a fresh Configurator load would. Dropping
    // the whole private tuple here changes a previously reserved generation.
    YAML::Node restored_private = YAML::Clone(game);
    if (!stitching::restore_generated_stitching_backend_choices(restored_private))
      return absl::FailedPreconditionError("Cannot restore generated stitching backend choices before saving");
    effective_backend_config.reset(hm::config::MergeNodes(YAML::Clone(lower), restored_private, false));
    HM_ASSIGN_OR_RETURN(matcher_name, canonical_matcher(effective_backend_config));
    HM_ASSIGN_OR_RETURN(backend_name, canonical_backend(effective_backend_config));
    HM_ASSIGN_OR_RETURN(run_autooptimizer, canonical_autooptimizer(effective_backend_config));
    HM_ASSIGN_OR_RETURN(projection_name, canonical_projection(effective_backend_config));
    HM_ASSIGN_OR_RETURN(matcher, stitching::ParseControlPointMatcher(matcher_name));
    HM_ASSIGN_OR_RETURN(backend, stitching::ParseMappingBackend(backend_name));
    HM_ASSIGN_OR_RETURN(projection, stitching::ParseStitchProjection(projection_name));
    if (backend != stitching::MappingBackend::kNona &&
        !get_node(effective_backend_config, "stitching.projection").has_value()) {
      projection = stitching::StitchProjection::kRectilinear;
      projection_name = stitching::StitchProjectionName(projection);
    }
    HM_RETURN_IF_ERROR(stitching::ValidateMappingBackendProjection(backend, projection));
    if (backend == stitching::MappingBackend::kNona && !run_autooptimizer) {
      return absl::InvalidArgumentError("The nona mapping backend requires stitching.run_autooptimizer=true");
    }
  }

  std::vector<double> projection_parameters;
  HM_ASSIGN_OR_RETURN(
      projection_parameters, stitching::read_stitch_projection_parameters(effective_backend_config, projection));
  stitching::StitchProjectionFraming projection_framing;
  HM_ASSIGN_OR_RETURN(projection_framing, stitching::read_stitch_projection_framing(effective_backend_config));
  if (backend == stitching::MappingBackend::kNona) {
    HM_RETURN_IF_ERROR(
        stitching::ValidateStitchProjectionFraming(projection, projection_parameters, projection_framing));
  }
  stitching::StitchCameraSelection camera;
  HM_ASSIGN_OR_RETURN(camera, stitching::read_stitch_camera_selection(effective));

  effective["stitching"]["control_point_matcher"] = matcher_name;
  effective["stitching"]["mapping_backend"] = backend_name;
  effective["stitching"]["projection"] = projection_name;
  effective["stitching"]["run_autooptimizer"] = run_autooptimizer;
  stitching::write_stitch_projection_parameters(effective, projection, projection_parameters);
  stitching::write_stitch_projection_framing(effective, projection_framing);
  stitching::write_stitch_camera_selection(effective, camera);

  stitching::ControlPointSelection selection;
  HM_ASSIGN_OR_RETURN(selection, stitching::read_control_point_selection(effective));
  stitching::ControlPointResolution resolution;
  HM_ASSIGN_OR_RETURN(resolution, stitching::read_control_point_resolution(effective));
  stitching::ControlPointFiltering filtering;
  HM_ASSIGN_OR_RETURN(filtering, stitching::read_control_point_filtering(effective));
  hm::onnx::ExecutionProvider provider;
  HM_ASSIGN_OR_RETURN(provider, stitching::read_control_point_execution_provider(effective));
  std::string calibration_frame_selection_fingerprint;
  HM_ASSIGN_OR_RETURN(calibration_frame_selection_fingerprint, stitching::player_frame_selection_fingerprint(effective));
  std::string manual_points;
  HM_ASSIGN_OR_RETURN(manual_points, stitching::manual_control_point_fingerprint(effective));
  const stitching::StitchingBackendChoices backend_choices{
      matcher_name,
      backend_name,
      projection_name,
      run_autooptimizer,
      projection_parameters,
      projection_framing,
      camera,
      resolution,
      provider,
      calibration_frame_selection_fingerprint,
      manual_points,
      filtering,
      selection};

  bool provider_changed = false;
  HM_ASSIGN_OR_RETURN(
      provider_changed, stitching::materialize_control_point_execution_provider(game, effective));
  bool filtering_changed = false;
  HM_ASSIGN_OR_RETURN(filtering_changed, stitching::materialize_control_point_filtering(game, effective));
  bool selection_changed = false;
  HM_ASSIGN_OR_RETURN(selection_changed, stitching::materialize_control_point_selection(game, effective));
  bool resolution_changed = false;
  HM_ASSIGN_OR_RETURN(resolution_changed, stitching::materialize_control_point_resolution(game, effective));
  bool rink_context_changed = false;
  HM_ASSIGN_OR_RETURN(rink_context_changed, stitching::materialize_stitch_rink_context(game, effective));
  bool mask_time_changed = false;
  HM_ASSIGN_OR_RETURN(mask_time_changed, stitching::materialize_rink_mask_frame_time(game, effective));
  std::vector<double> private_projection_parameters;
  HM_ASSIGN_OR_RETURN(
      private_projection_parameters, stitching::read_stitch_projection_parameters(game, projection));
  // Omitted private framing leaves inherit the baseline/user layer. Comparing
  // them against the parser's structural defaults would spuriously rewrite a
  // restored partial map and discard its generated-choice provenance.
  const YAML::Node private_framing_config =
      hm::config::MergeNodes(YAML::Clone(lower), YAML::Clone(game), false);
  stitching::StitchProjectionFraming private_projection_framing;
  HM_ASSIGN_OR_RETURN(private_projection_framing, stitching::read_stitch_projection_framing(private_framing_config));
  stitching::StitchProjectionFraming private_worker_framing;
  HM_ASSIGN_OR_RETURN(private_worker_framing, stitching::read_stitch_projection_framing(game));
  const bool materializes_inherited_framing =
      private_projection_framing == projection_framing && private_worker_framing != projection_framing;
  const bool needs_worker_framing = reserve_generation && backend == stitching::MappingBackend::kNona &&
      private_worker_framing != projection_framing;
  YAML::Node private_camera_config = YAML::Clone(lower);
  const YAML::Node private_stitching = game["stitching"];
  if (private_stitching && private_stitching.IsMap()) {
    for (const char* key :
         {"camera_configs",
          "camera_config",
          "camera_fov",
          "input_lens",
          "camera_automation",
          "input_cameras",
          "input_start_times"}) {
      const YAML::Node value = private_stitching[key];
      if (value && value.IsDefined())
        private_camera_config["stitching"][key] = YAML::Clone(value);
    }
  }
  stitching::StitchCameraSelection private_camera;
  HM_ASSIGN_OR_RETURN(private_camera, stitching::read_stitch_camera_selection(private_camera_config));

  std::optional<YAML::Node> displaced_generated_projection_parameters;
  const auto displaced_parameters = get_node(game, "stitching.projection_parameters." + projection_name);
  if (displaced_parameters.has_value() && displaced_parameters->IsSequence())
    displaced_generated_projection_parameters = YAML::Clone(*displaced_parameters);
  std::optional<std::string> private_parameter_projection;
  if (private_projection.has_value() && private_projection->IsScalar()) {
    try {
      const auto parsed_private_projection = stitching::ParseStitchProjection(private_projection->as<std::string>());
      if (parsed_private_projection.ok())
        private_parameter_projection = stitching::StitchProjectionName(*parsed_private_projection);
    } catch (const YAML::Exception&) {
    }
  }
  const bool generated_projection_displaces_inactive_parameters =
      displaced_generated_projection_parameters.has_value() &&
      displaced_generated_projection_parameters->IsSequence() &&
      (!private_parameter_projection.has_value() || *private_parameter_projection != projection_name);

  const auto frozen = get_node(effective, "stitching.auto_input_lens_frozen");
  const auto private_frozen = get_node(game, "stitching.auto_input_lens_frozen");
  const bool freeze_changed =
      frozen.has_value() && (!private_frozen.has_value() || YAML::Dump(*frozen) != YAML::Dump(*private_frozen));
  const bool private_matches = private_matcher_value.has_value() && *private_matcher_value == matcher &&
      private_backend_value.has_value() && *private_backend_value == backend && private_projection_value.has_value() &&
      *private_projection_value == projection && private_autooptimizer_value.has_value() &&
      *private_autooptimizer_value == run_autooptimizer && private_projection_parameters == projection_parameters &&
      private_projection_framing == projection_framing && private_camera == camera &&
      private_camera.same_automation(camera);
  if (private_matches && !needs_worker_framing) {
    // Materializing independent runtime choices must not expand an unchanged
    // partial framing map or discard retained backend restoration metadata.
    if (freeze_changed)
      game["stitching"]["auto_input_lens_frozen"] = YAML::Clone(*frozen);
    if (freeze_changed || provider_changed || filtering_changed || selection_changed || resolution_changed ||
        rink_context_changed || mask_time_changed || restored_generated ||
        reserve_generation) {
      return backend_choices;
    }
    return std::nullopt;
  }

  game["stitching"]["control_point_matcher"] = matcher_name;
  game["stitching"]["mapping_backend"] = backend_name;
  game["stitching"]["projection"] = projection_name;
  game["stitching"]["run_autooptimizer"] = run_autooptimizer;
  stitching::write_stitch_projection_parameters(game, projection, projection_parameters);
  stitching::write_stitch_projection_framing(game, projection_framing);
  stitching::write_stitch_camera_selection(game, camera);
  if (frozen.has_value())
    game["stitching"]["auto_input_lens_frozen"] = YAML::Clone(*frozen);
  if (private_values_present && !generated_private_values && inherit_backend_choices &&
      !materializes_inherited_framing) {
    remove_yaml_key_path(game, {"hstream_ui", "generated_stitching_backend_choices"});
  } else {
    game["hstream_ui"]["generated_stitching_backend_choices"]["control_point_matcher"] = matcher_name;
    game["hstream_ui"]["generated_stitching_backend_choices"]["mapping_backend"] = backend_name;
    game["hstream_ui"]["generated_stitching_backend_choices"]["projection"] = projection_name;
    game["hstream_ui"]["generated_stitching_backend_choices"]["run_autooptimizer"] = run_autooptimizer;
    YAML::Node generated_parameters(YAML::NodeType::Sequence);
    for (double parameter : projection_parameters)
      generated_parameters.push_back(parameter);
    game["hstream_ui"]["generated_stitching_backend_choices"]["projection_parameters"] =
        generated_parameters;
    YAML::Node generated_framing =
        game["hstream_ui"]["generated_stitching_backend_choices"]["projection_framing"];
    generated_framing["auto_fov"] = projection_framing.auto_fov;
    generated_framing["horizontal_fov"] = projection_framing.horizontal_fov;
    generated_framing["auto_canvas"] = projection_framing.auto_canvas;
    generated_framing["auto_crop"] = projection_framing.auto_crop;
    generated_framing["rotation_degrees"] =
        std::vector<double>(projection_framing.rotation_degrees.begin(), projection_framing.rotation_degrees.end());
    generated_framing["crop"] = std::vector<double>(projection_framing.crop.begin(), projection_framing.crop.end());
    // Generated-value restoration compares the persisted tuple without venue
    // context; preserve omission here while immutable generation claims record
    // the resolved rotation separately.
    if (projection_framing.rotation_inherited)
      generated_framing.remove("rotation_degrees");
    if (persisted_values_are_generated && persisted_previous_matcher.has_value() &&
        persisted_previous_matcher->IsScalar()) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_control_point_matcher"] =
          persisted_previous_matcher->as<std::string>();
    } else if (persisted_matcher_present && !persisted_values_are_generated) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_control_point_matcher"] =
          persisted_matcher->as<std::string>();
    } else {
      remove_yaml_key_path(
          game, {"hstream_ui", "generated_stitching_backend_choices", "previous_control_point_matcher"});
    }
    if (persisted_values_are_generated && persisted_previous_backend.has_value() &&
        persisted_previous_backend->IsScalar()) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_mapping_backend"] =
          persisted_previous_backend->as<std::string>();
    } else if (persisted_backend_present && !persisted_values_are_generated) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_mapping_backend"] =
          persisted_backend->as<std::string>();
    } else {
      remove_yaml_key_path(
          game, {"hstream_ui", "generated_stitching_backend_choices", "previous_mapping_backend"});
    }
    const bool persisted_autooptimizer_is_generated =
        persisted_values_are_generated && persisted_generated_autooptimizer_value.has_value();
    if (persisted_autooptimizer_is_generated && persisted_previous_autooptimizer_value.has_value()) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_run_autooptimizer"] =
          *persisted_previous_autooptimizer_value;
    } else if (persisted_autooptimizer_present && !persisted_autooptimizer_is_generated) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_run_autooptimizer"] =
          *persisted_autooptimizer_value;
    } else {
      remove_yaml_key_path(
          game, {"hstream_ui", "generated_stitching_backend_choices", "previous_run_autooptimizer"});
    }
    const bool persisted_projection_is_generated =
        persisted_values_are_generated && persisted_generated_projection.has_value();
    if (persisted_projection_is_generated && persisted_previous_projection.has_value() &&
        persisted_previous_projection->IsScalar()) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection"] =
          persisted_previous_projection->as<std::string>();
    } else if (persisted_projection_present && !persisted_projection_is_generated) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection"] =
          persisted_projection->as<std::string>();
    } else {
      remove_yaml_key_path(
          game, {"hstream_ui", "generated_stitching_backend_choices", "previous_projection"});
    }
    const bool persisted_parameters_are_generated =
        persisted_values_are_generated && persisted_generated_projection_parameters.has_value();
    std::string persisted_parameter_projection = projection_name;
    if (persisted_projection_present) {
      const auto parsed_persisted_projection =
          stitching::ParseStitchProjection(persisted_projection->as<std::string>());
      if (parsed_persisted_projection.ok())
        persisted_parameter_projection = stitching::StitchProjectionName(*parsed_persisted_projection);
    }
    const auto persisted_parameter_path =
        get_node(persisted, "stitching.projection_parameters." + persisted_parameter_projection);
    std::optional<YAML::Node> edited_previous_projection_parameters;
    if (persisted_parameters_are_generated && persisted_previous_projection.has_value() &&
        persisted_previous_projection->IsScalar() && persisted_generated_projection.has_value() &&
        persisted_generated_projection->IsScalar()) {
      const auto previous = stitching::ParseStitchProjection(persisted_previous_projection->as<std::string>());
      const auto generated = stitching::ParseStitchProjection(persisted_generated_projection->as<std::string>());
      if (previous.ok() && generated.ok() && *previous != *generated) {
        const auto current = get_node(
            game,
            "stitching.projection_parameters." + std::string(stitching::StitchProjectionName(*previous)));
        if (current.has_value() && current->IsSequence())
          edited_previous_projection_parameters = YAML::Clone(*current);
      }
    }
    if (edited_previous_projection_parameters.has_value()) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_parameters"] =
          YAML::Clone(*edited_previous_projection_parameters);
    } else if (
        persisted_parameters_are_generated && persisted_previous_projection_parameters.has_value() &&
        persisted_previous_projection_parameters->IsSequence()) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_parameters"] =
          YAML::Clone(*persisted_previous_projection_parameters);
    } else if (
        persisted_parameter_path.has_value() && persisted_parameter_path->IsSequence() &&
        !persisted_parameters_are_generated) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_parameters"] =
          YAML::Clone(*persisted_parameter_path);
    } else {
      remove_yaml_key_path(
          game, {"hstream_ui", "generated_stitching_backend_choices", "previous_projection_parameters"});
    }
    if (generated_projection_displaces_inactive_parameters) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_generated_projection_parameters"] =
          YAML::Clone(*displaced_generated_projection_parameters);
    } else {
      remove_yaml_key_path(
          game,
          {"hstream_ui", "generated_stitching_backend_choices", "previous_generated_projection_parameters"});
    }
    const bool persisted_framing_is_generated =
        persisted_values_are_generated && persisted_generated_projection_framing.has_value();
    if (persisted_framing_is_generated && persisted_previous_projection_framing.has_value() &&
        persisted_previous_projection_framing->IsMap()) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_framing"] =
          YAML::Clone(*persisted_previous_projection_framing);
    } else if (
        persisted_projection_framing.has_value() && persisted_projection_framing->IsMap() &&
        !persisted_framing_is_generated) {
      game["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_framing"] =
          YAML::Clone(*persisted_projection_framing);
    } else {
      remove_yaml_key_path(
          game, {"hstream_ui", "generated_stitching_backend_choices", "previous_projection_framing"});
    }
  }
  return backend_choices;
}
} // namespace hm::stitching
