cmake_minimum_required(VERSION 3.25)

project(StrategyGame VERSION 0.1.0 LANGUAGES CXX)

option(STRATEGY_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(STRATEGY_BUILD_TESTS "Build lightweight tests" ON)

file(GLOB_RECURSE STRATEGY_FORMAT_FILES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_SOURCE_DIR}/src/*.hpp"
    "${CMAKE_SOURCE_DIR}/tests/*.cpp"
)
find_program(STRATEGY_CLANG_FORMAT NAMES clang-format clang-format-20 clang-format-19)
if(STRATEGY_CLANG_FORMAT)
    add_custom_target(format
        COMMAND "${STRATEGY_CLANG_FORMAT}" -i ${STRATEGY_FORMAT_FILES}
        COMMENT "Formatting StrategyGame C++ sources"
        VERBATIM
    )
    add_custom_target(format-check
        COMMAND "${STRATEGY_CLANG_FORMAT}" --dry-run --Werror ${STRATEGY_FORMAT_FILES}
        COMMENT "Checking StrategyGame C++ formatting"
        VERBATIM
    )
endif()

find_package(SDL3 CONFIG REQUIRED)
find_package(glad CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(assimp CONFIG REQUIRED)
find_package(RapidJSON CONFIG REQUIRED)
find_package(Stb REQUIRED)
find_package(Freetype REQUIRED)
find_package(RmlUi CONFIG REQUIRED)

function(strategy_target target)
    target_include_directories(${target} PUBLIC "${CMAKE_SOURCE_DIR}/src")
    target_compile_features(${target} PUBLIC cxx_std_20)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus)
        if(STRATEGY_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        if(STRATEGY_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# Foundational data and services.
add_library(strategy_core INTERFACE)
target_include_directories(strategy_core INTERFACE "${CMAKE_SOURCE_DIR}/src")
target_compile_features(strategy_core INTERFACE cxx_std_20)
target_link_libraries(strategy_core INTERFACE glm::glm)

add_library(strategy_diagnostics STATIC src/diagnostics/Logger.cpp)
strategy_target(strategy_diagnostics)
target_link_libraries(strategy_diagnostics PUBLIC strategy_core)

add_library(strategy_localization STATIC src/localization/Text.cpp)
strategy_target(strategy_localization)
target_link_libraries(strategy_localization PUBLIC strategy_core RapidJSON)

add_library(strategy_input STATIC src/input/KeyBindings.cpp)
strategy_target(strategy_input)
target_link_libraries(strategy_input PUBLIC strategy_core SDL3::SDL3 PRIVATE strategy_localization)

add_library(strategy_players STATIC
    src/players/PlayerRegistry.cpp
)
strategy_target(strategy_players)
target_link_libraries(strategy_players PUBLIC strategy_core)

add_library(strategy_terrain STATIC
    src/terrain/TerrainTerraces.cpp
    src/terrain/TerrainV2Recipe.cpp
    src/terrain/TerrainV2Plan.cpp
    src/terrain/TerrainV2Generator.cpp
    src/terrain/TerrainV2Access.cpp
    src/terrain/TerrainSupport.cpp
    src/terrain/SurfaceGeometry.cpp
    src/terrain/Terrain.cpp
    src/terrain/TerrainBiomeGenerator.cpp
    src/terrain/TerrainGeneration.cpp
    src/terrain/TerrainGenerationPipeline.cpp
    src/terrain/TerrainLayoutGenerator.cpp
    src/terrain/TerrainWaterGenerator.cpp
)
strategy_target(strategy_terrain)
target_link_libraries(strategy_terrain PUBLIC strategy_core RapidJSON)

# World storage and spatial services.
add_library(strategy_world STATIC
    src/world/World.cpp
    src/world/Collision.cpp
    src/world/PowerPlacement.cpp
    src/world/Navigation.cpp
    src/world/SpatialShape.cpp
    src/world/WorldGeneration.cpp
    src/world/ResourceFringe.cpp
    src/world/Vegetation.cpp
)
strategy_target(strategy_world)
target_link_libraries(strategy_world
    PUBLIC strategy_core strategy_players strategy_terrain
    PRIVATE strategy_localization
)

add_library(strategy_gameplay STATIC src/gameplay/GameplayCatalogue.cpp)
strategy_target(strategy_gameplay)
target_link_libraries(strategy_gameplay PUBLIC strategy_world RapidJSON)

# Presentation-ready data assembled outside the renderer.
add_library(strategy_ui_model STATIC
    src/ui/EntityHudModel.cpp
    src/ui/OrderOverlay.cpp
)
strategy_target(strategy_ui_model)
target_link_libraries(strategy_ui_model
    PUBLIC strategy_gameplay strategy_world
    PRIVATE strategy_localization
)

add_library(strategy_simulation STATIC
    src/simulation/CombatRules.cpp
    src/simulation/VehicleControl.cpp
    src/simulation/UnitDeployment.cpp
    src/simulation/UnitFormation.cpp
    src/simulation/UnitMovement.cpp
    src/simulation/GameSession.cpp
    src/simulation/CommandCodec.cpp
    src/simulation/PowerGridSystem.cpp
    src/simulation/StateChecksum.cpp
)
strategy_target(strategy_simulation)
target_link_libraries(strategy_simulation
    PUBLIC strategy_gameplay strategy_players strategy_terrain strategy_world
    PRIVATE strategy_localization
)

# Storage and configuration are independent of presentation.
add_library(strategy_persistence STATIC
    src/persistence/GameConfig.cpp
    src/persistence/MatchSetupProfile.cpp
    src/persistence/SaveGame.cpp
)
strategy_target(strategy_persistence)
target_link_libraries(strategy_persistence
    PUBLIC strategy_gameplay strategy_players strategy_world strategy_input RapidJSON
)

add_library(strategy_audio STATIC src/audio/AudioSystem.cpp)
strategy_target(strategy_audio)
target_link_libraries(strategy_audio PUBLIC strategy_core RapidJSON SDL3::SDL3)

# CPU asset import has no graphics dependency and is safe on worker threads or headless builds.
add_library(strategy_resource_sites STATIC src/world/ResourceSiteMap.cpp)
strategy_target(strategy_resource_sites)
target_link_libraries(strategy_resource_sites PUBLIC strategy_core)
target_link_libraries(strategy_world PRIVATE strategy_resource_sites)

add_library(strategy_asset_data STATIC src/assets/ModelAsset.cpp)
strategy_target(strategy_asset_data)
target_include_directories(strategy_asset_data PRIVATE ${Stb_INCLUDE_DIR})
target_link_libraries(strategy_asset_data PUBLIC strategy_core assimp::assimp)

# Render-thread ownership of uploaded model resources.
add_library(strategy_assets STATIC
    src/assets/AssetManifest.cpp
    src/assets/IconAtlas.cpp
    src/assets/Model.cpp
    src/assets/ParticleEffectDefinitions.cpp
    src/assets/ResourceManager.cpp
    src/assets/Texture.cpp
)
strategy_target(strategy_assets)
target_link_libraries(strategy_assets PUBLIC strategy_asset_data strategy_core glad::glad RapidJSON)

add_library(strategy_particles STATIC
    src/particles/ParticleSystem.cpp
)
strategy_target(strategy_particles)
target_link_libraries(strategy_particles PUBLIC strategy_assets strategy_core)

add_library(strategy_camera STATIC
    src/game/RtsCamera.cpp
    src/game/ThirdPersonCamera.cpp
)
strategy_target(strategy_camera)
target_link_libraries(strategy_camera PUBLIC strategy_core)

add_library(strategy_scaffolds STATIC src/render/ScaffoldGeometry.cpp)
strategy_target(strategy_scaffolds)
target_link_libraries(strategy_scaffolds PUBLIC strategy_terrain)

add_library(strategy_render STATIC
    src/render/ResourceSiteTexture.cpp
    src/render/FontRenderer.cpp
    src/render/MaterialManager.cpp
    src/render/ParticleRenderer.cpp
    src/render/RenderCommandQueue.cpp
    src/render/RenderGraph.cpp
    src/render/RenderPass.cpp
    src/render/Renderer.cpp
    src/render/RmlUiManager.cpp
    src/render/ShaderManager.cpp
    src/render/UiRenderer.cpp
    src/render/VegetationRenderCache.cpp
    src/render/TerrainBackdrop.cpp
)
strategy_target(strategy_render)
target_link_libraries(strategy_render PRIVATE strategy_scaffolds)
target_compile_definitions(strategy_render PRIVATE
    $<$<CONFIG:Debug>:STRATEGY_SHADER_HOT_RELOAD=1>
)
target_link_libraries(strategy_render
    PRIVATE strategy_resource_sites
    PUBLIC strategy_assets strategy_camera strategy_diagnostics strategy_particles strategy_persistence strategy_players
           strategy_terrain strategy_world SDL3::SDL3 glad::glad Freetype::Freetype RmlUi::RmlUi
    PRIVATE strategy_localization strategy_ui_model
)
target_include_directories(strategy_render PRIVATE ${Stb_INCLUDE_DIR})

# Interactive states compose engine subsystems but own no platform loop.
add_library(strategy_states STATIC
    src/game/GameplayParticlePresenter.cpp
    src/game/PlayState.cpp
    src/game/BuildState.cpp
    src/game/StartMenuState.cpp
    src/game/MatchSetupState.cpp
    src/game/SettingsState.cpp
)
strategy_target(strategy_states)
target_link_libraries(strategy_states
    PUBLIC strategy_audio strategy_camera strategy_diagnostics strategy_gameplay strategy_persistence
           strategy_players strategy_render strategy_simulation strategy_world SDL3::SDL3
    PRIVATE strategy_localization strategy_ui_model
)

add_library(strategy_app STATIC
    src/app/Application.cpp
    src/app/StateStack.cpp
)
strategy_target(strategy_app)
target_link_libraries(strategy_app
    PUBLIC strategy_audio strategy_diagnostics strategy_persistence strategy_render strategy_states SDL3::SDL3 glad::glad
    PRIVATE strategy_localization
)

add_executable(strategy_game src/main.cpp src/platform/GraphicsPreference.cpp)
strategy_target(strategy_game)
target_link_libraries(strategy_game PRIVATE strategy_app)
set_target_properties(strategy_game PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

if(STRATEGY_BUILD_TESTS)
    enable_testing()

    add_executable(terrain_v2_session_tests tests/TerrainV2SessionTests.cpp)
    strategy_target(terrain_v2_session_tests)
    target_link_libraries(terrain_v2_session_tests PRIVATE strategy_simulation strategy_persistence)
    foreach(layout open_plains central_water rolling_hills central_hill continental)
        add_test(NAME terrain_v2_sessions_${layout} COMMAND terrain_v2_session_tests)
        set_tests_properties(terrain_v2_sessions_${layout} PROPERTIES
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS "generation" TIMEOUT 600
            ENVIRONMENT "STRATEGY_V2_AUDIT_LAYOUT=${layout}")
    endforeach()

    add_executable(terrain_v2_opening_tests tests/TerrainV2OpeningTests.cpp)
    strategy_target(terrain_v2_opening_tests)
    target_link_libraries(terrain_v2_opening_tests PRIVATE strategy_simulation)
    add_test(NAME terrain_v2_openings COMMAND terrain_v2_opening_tests)
    set_tests_properties(terrain_v2_openings PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS "generation" TIMEOUT 90)
    add_executable(terrain_v2_tests tests/TerrainV2Tests.cpp)
    strategy_target(terrain_v2_tests)
    target_link_libraries(terrain_v2_tests PRIVATE strategy_simulation strategy_persistence)
    add_test(NAME terrain_v2_generation COMMAND terrain_v2_tests)
    set_tests_properties(terrain_v2_generation PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS "generation" TIMEOUT 120)

    foreach(layout open_plains central_water rolling_hills central_hill continental)
        add_executable(terrain_v2_field_${layout}_tests tests/TerrainV2FieldTests.cpp)
        strategy_target(terrain_v2_field_${layout}_tests)
        target_sources(terrain_v2_field_${layout}_tests PRIVATE tests/TestMain.cpp)
        target_link_libraries(terrain_v2_field_${layout}_tests PRIVATE strategy_terrain)
        target_compile_definitions(terrain_v2_field_${layout}_tests PRIVATE STRATEGY_V2_AUDIT_LAYOUT="${layout}")
        add_test(NAME terrain_v2_fields_${layout} COMMAND terrain_v2_field_${layout}_tests)
        set_tests_properties(terrain_v2_fields_${layout} PROPERTIES
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS "generation" TIMEOUT 300)
    endforeach()

    add_executable(terrain_tests tests/TerrainTests.cpp)
    strategy_target(terrain_tests)
    target_link_libraries(terrain_tests PRIVATE strategy_terrain)
    add_test(NAME terrain_queries COMMAND terrain_tests)
    set_tests_properties(terrain_queries PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(game_system_tests tests/GameSystemTests.cpp)
    strategy_target(game_system_tests)
    target_link_libraries(game_system_tests
        PRIVATE strategy_camera strategy_gameplay strategy_simulation strategy_world
    )
    add_test(NAME game_systems COMMAND game_system_tests)
    set_tests_properties(game_systems PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(camera_tests tests/CameraTests.cpp)
    strategy_target(camera_tests)
    target_link_libraries(camera_tests PRIVATE strategy_camera)
    add_test(NAME camera_controls COMMAND camera_tests)

    add_executable(resource_delivery_tests tests/ResourceDeliveryTests.cpp)
    strategy_target(resource_delivery_tests)
    target_link_libraries(resource_delivery_tests
        PRIVATE strategy_gameplay strategy_simulation strategy_world
    )
    add_test(NAME resource_delivery_routing COMMAND resource_delivery_tests)
    set_tests_properties(resource_delivery_routing PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(drone_reliability_tests tests/DroneReliabilityTests.cpp)
    strategy_target(drone_reliability_tests)
    target_link_libraries(drone_reliability_tests
        PRIVATE strategy_gameplay strategy_simulation strategy_world
    )
    add_test(NAME drone_reliability COMMAND drone_reliability_tests)
    set_tests_properties(drone_reliability PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(power_grid_system_tests tests/PowerGridSystemTests.cpp)
    add_executable(key_bindings_tests tests/KeyBindingsTests.cpp)
    strategy_target(key_bindings_tests)
    target_link_libraries(key_bindings_tests PRIVATE strategy_persistence)
    add_test(NAME key_bindings COMMAND key_bindings_tests)
    set_tests_properties(key_bindings PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_executable(construction_queue_tests tests/ConstructionQueueTests.cpp)
    strategy_target(construction_queue_tests)
    target_link_libraries(construction_queue_tests PRIVATE strategy_simulation strategy_persistence)
    add_test(NAME construction_queue COMMAND construction_queue_tests)
    set_tests_properties(construction_queue PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_executable(tank_combat_tests tests/TankCombatTests.cpp tests/TestMain.cpp)
    add_executable(formation_tests tests/FormationTests.cpp tests/TestMain.cpp)
    strategy_target(formation_tests)
    target_link_libraries(formation_tests PRIVATE strategy_simulation strategy_persistence)
    add_test(NAME unit_formations COMMAND formation_tests)
    set_tests_properties(unit_formations PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
    add_executable(tactical_order_tests tests/TacticalOrderTests.cpp tests/TestMain.cpp)
    strategy_target(tactical_order_tests)
    target_link_libraries(tactical_order_tests PRIVATE strategy_simulation strategy_persistence)
    add_test(NAME unit_tactical_orders COMMAND tactical_order_tests)
    set_tests_properties(unit_tactical_orders PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
    add_executable(unit_movement_tests tests/UnitMovementTests.cpp tests/TestMain.cpp)
    strategy_target(unit_movement_tests)
    target_link_libraries(unit_movement_tests PRIVATE strategy_simulation)
    add_test(NAME unit_group_movement COMMAND unit_movement_tests)
    set_tests_properties(unit_group_movement PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
    add_executable(combat_audio_tests tests/CombatAudioTests.cpp tests/TestMain.cpp)
    strategy_target(combat_audio_tests)
    target_link_libraries(combat_audio_tests PRIVATE strategy_audio)
    add_test(NAME combat_audio_playback COMMAND combat_audio_tests)
    set_tests_properties(combat_audio_playback PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    strategy_target(tank_combat_tests)
    target_link_libraries(tank_combat_tests PRIVATE strategy_simulation strategy_persistence)
    add_test(NAME tank_movement_combat COMMAND tank_combat_tests)
    set_tests_properties(tank_movement_combat PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
    add_executable(tank_production_tests tests/TankProductionTests.cpp tests/TestMain.cpp)
    strategy_target(tank_production_tests)
    target_link_libraries(tank_production_tests PRIVATE strategy_simulation strategy_persistence)
    add_test(NAME tank_factory_production COMMAND tank_production_tests)
    set_tests_properties(tank_factory_production PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
    add_executable(power_placement_tests tests/PowerPlacementTests.cpp)
    strategy_target(power_placement_tests)
    target_link_libraries(power_placement_tests PRIVATE strategy_simulation)
    add_test(NAME power_placement COMMAND power_placement_tests)
    set_tests_properties(power_placement PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    strategy_target(power_grid_system_tests)
    target_link_libraries(power_grid_system_tests
        PRIVATE strategy_gameplay strategy_simulation strategy_world
    )
    add_test(NAME power_grid_topology COMMAND power_grid_system_tests)
    set_tests_properties(power_grid_topology PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(spatial_shape_tests tests/SpatialShapeTests.cpp)
    strategy_target(spatial_shape_tests)
    target_link_libraries(spatial_shape_tests PRIVATE strategy_world)
    add_test(NAME spatial_shapes COMMAND spatial_shape_tests)

    add_executable(vegetation_tests tests/VegetationTests.cpp)
    strategy_target(vegetation_tests)
    target_link_libraries(vegetation_tests PRIVATE strategy_gameplay strategy_world)
    add_test(NAME vegetation_generation COMMAND vegetation_tests)
    set_tests_properties(vegetation_generation PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(resource_field_generation_tests tests/ResourceFieldGenerationTests.cpp)
    strategy_target(resource_field_generation_tests)
    target_link_libraries(resource_field_generation_tests PRIVATE strategy_gameplay strategy_world)
    add_test(NAME resource_field_generation COMMAND resource_field_generation_tests)
    set_tests_properties(resource_field_generation
        PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(opening_generation_tests tests/OpeningGenerationTests.cpp)
    strategy_target(opening_generation_tests)
    target_link_libraries(opening_generation_tests PRIVATE strategy_gameplay strategy_world)
    add_test(NAME opening_generation COMMAND opening_generation_tests)
    set_tests_properties(opening_generation PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS "fast;generation" TIMEOUT 30)

    add_executable(map_generation_audit_tests tests/MapGenerationAuditTests.cpp)
    strategy_target(map_generation_audit_tests)
    target_link_libraries(map_generation_audit_tests PRIVATE strategy_gameplay strategy_simulation strategy_world)
    add_test(NAME map_generation_audit COMMAND map_generation_audit_tests)
    set_tests_properties(map_generation_audit PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS "generation;audit" TIMEOUT 1800)

    add_executable(entity_hud_model_tests tests/EntityHudModelTests.cpp)
    add_executable(scaffold_geometry_tests tests/ScaffoldGeometryTests.cpp)
    strategy_target(scaffold_geometry_tests)
    target_link_libraries(scaffold_geometry_tests PRIVATE strategy_scaffolds)
    add_test(NAME scaffold_geometry COMMAND scaffold_geometry_tests)
    set_tests_properties(scaffold_geometry PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_executable(satellite_tests tests/SatelliteTests.cpp)
    strategy_target(satellite_tests)
    target_link_libraries(satellite_tests PRIVATE strategy_simulation strategy_persistence)
    add_test(NAME satellite COMMAND satellite_tests)
    set_tests_properties(satellite PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(terrain_grading_tests tests/TerrainGradingTests.cpp)
    strategy_target(terrain_grading_tests)
    target_link_libraries(terrain_grading_tests PRIVATE strategy_simulation strategy_persistence)
    add_test(NAME terrain_grading COMMAND terrain_grading_tests)
    set_tests_properties(terrain_grading PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_executable(placement_planning_tests tests/PlacementPlanningTests.cpp)
    strategy_target(placement_planning_tests)
    target_link_libraries(placement_planning_tests PRIVATE strategy_simulation strategy_persistence)
    add_test(NAME placement_planning COMMAND placement_planning_tests)
    set_tests_properties(placement_planning PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    add_executable(building_placement_tests tests/BuildingPlacementTests.cpp)
    strategy_target(building_placement_tests)
    target_link_libraries(building_placement_tests PRIVATE strategy_simulation)
    add_test(NAME building_placement COMMAND building_placement_tests)
    set_tests_properties(building_placement PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    strategy_target(entity_hud_model_tests)
    target_link_libraries(entity_hud_model_tests PRIVATE strategy_ui_model)
    add_test(NAME entity_hud_model COMMAND entity_hud_model_tests)
    add_executable(order_overlay_tests tests/OrderOverlayTests.cpp tests/TestMain.cpp)
    strategy_target(order_overlay_tests)
    target_link_libraries(order_overlay_tests PRIVATE strategy_ui_model)
    add_test(NAME order_overlay COMMAND order_overlay_tests)
    set_tests_properties(order_overlay PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(entity_hud_model PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(definition_registry_tests tests/DefinitionRegistryTests.cpp)
    strategy_target(definition_registry_tests)
    target_link_libraries(definition_registry_tests PRIVATE strategy_gameplay)
    add_test(NAME definition_registry_validation COMMAND definition_registry_tests)
    set_tests_properties(definition_registry_validation
        PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(persistence_tests tests/PersistenceTests.cpp)
    strategy_target(persistence_tests)
    target_link_libraries(persistence_tests PRIVATE strategy_persistence)
    add_test(NAME persistence_round_trip COMMAND persistence_tests)
    set_tests_properties(persistence_round_trip PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(asset_import_tests tests/AssetImportTests.cpp)
    strategy_target(asset_import_tests)
    target_link_libraries(asset_import_tests PRIVATE strategy_asset_data)
    add_test(NAME asset_imports COMMAND asset_import_tests)
    set_tests_properties(asset_imports PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(particle_effect_definition_tests tests/ParticleEffectDefinitionTests.cpp)
    strategy_target(particle_effect_definition_tests)
    target_link_libraries(particle_effect_definition_tests PRIVATE strategy_assets)
    add_test(NAME particle_effect_definitions COMMAND particle_effect_definition_tests)
    set_tests_properties(particle_effect_definitions
        PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(particle_system_tests tests/ParticleSystemTests.cpp)
    strategy_target(particle_system_tests)
    target_link_libraries(particle_system_tests PRIVATE strategy_particles)
    add_test(NAME particle_system_runtime COMMAND particle_system_tests)
    set_tests_properties(particle_system_runtime
        PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(state_stack_tests tests/StateStackTests.cpp)
    strategy_target(state_stack_tests)
    target_link_libraries(state_stack_tests PRIVATE strategy_app)
    add_test(NAME state_stack_transitions COMMAND state_stack_tests)
    set_tests_properties(state_stack_transitions PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(renderer_integration_tests tests/RendererIntegrationTests.cpp)
    target_sources(renderer_integration_tests PRIVATE src/platform/GraphicsPreference.cpp)
    add_executable(resource_site_tests tests/ResourceSiteMapTests.cpp
        tests/reference/ResourceSiteMapReference.cpp)
    strategy_target(resource_site_tests)
    target_link_libraries(resource_site_tests PRIVATE strategy_resource_sites)
    add_test(NAME resource_site_cache COMMAND resource_site_tests)
    set_tests_properties(resource_site_cache PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    strategy_target(renderer_integration_tests)
    target_compile_definitions(renderer_integration_tests PRIVATE
        $<$<CONFIG:Debug>:STRATEGY_EXPECT_SHADER_HOT_RELOAD=1>)
    target_link_libraries(renderer_integration_tests PRIVATE strategy_render strategy_simulation strategy_states)
    add_test(NAME explored_static_visibility COMMAND renderer_integration_tests)
    add_test(NAME navigation_keybind_controls COMMAND renderer_integration_tests)
    set_tests_properties(navigation_keybind_controls PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" ENVIRONMENT "STRATEGY_RENDER_CASE=navigation_keys")
    add_test(NAME repeat_placement_controls COMMAND renderer_integration_tests)
    set_tests_properties(repeat_placement_controls PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" ENVIRONMENT "STRATEGY_RENDER_CASE=repeat_placement")
    add_test(NAME keybind_settings_controls COMMAND renderer_integration_tests)
    set_tests_properties(keybind_settings_controls PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" ENVIRONMENT "STRATEGY_RENDER_CASE=keybind_settings")
    add_test(NAME factory_rally_controls COMMAND renderer_integration_tests)
    set_tests_properties(factory_rally_controls PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        ENVIRONMENT "STRATEGY_RENDER_CASE=factory_rally")
    add_test(NAME edge_exploration_visuals COMMAND renderer_integration_tests)
    add_test(NAME resource_grant_controls COMMAND renderer_integration_tests)
    set_tests_properties(resource_grant_controls PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        ENVIRONMENT "STRATEGY_RENDER_CASE=resource_grant")
    add_test(NAME remembered_entity_culling COMMAND renderer_integration_tests)
    set_tests_properties(remembered_entity_culling PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        ENVIRONMENT "STRATEGY_RENDER_CASE=remembered_culling")
    set_tests_properties(edge_exploration_visuals PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        ENVIRONMENT "STRATEGY_RENDER_CASE=edge_exploration")
    add_test(NAME tank_factory_visuals COMMAND renderer_integration_tests)
    set_tests_properties(tank_factory_visuals PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        ENVIRONMENT "STRATEGY_RENDER_CASE=tank_factory")
    add_test(NAME tank_combat_visuals COMMAND renderer_integration_tests)
    add_test(NAME tank_direct_controls COMMAND renderer_integration_tests)
    add_test(NAME formation_controls COMMAND renderer_integration_tests)
    set_tests_properties(formation_controls PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" ENVIRONMENT "STRATEGY_RENDER_CASE=formation_controls")
    set_tests_properties(tank_direct_controls PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        ENVIRONMENT "STRATEGY_RENDER_CASE=tank_controls")
    set_tests_properties(tank_combat_visuals PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        ENVIRONMENT "STRATEGY_RENDER_CASE=tank_combat")
    add_test(NAME power_building_visuals COMMAND renderer_integration_tests)
    set_tests_properties(power_building_visuals PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        ENVIRONMENT "STRATEGY_RENDER_CASE=power_buildings")
    add_test(NAME power_placement_controls COMMAND renderer_integration_tests)
    set_tests_properties(power_placement_controls PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        ENVIRONMENT "STRATEGY_RENDER_CASE=power_placement")
    set_tests_properties(explored_static_visibility PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        ENVIRONMENT "STRATEGY_RENDER_CASE=explored_static")
    add_test(NAME renderer_integration COMMAND renderer_integration_tests)
    set_tests_properties(renderer_integration PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(render_architecture_tests tests/RenderArchitectureTests.cpp)
    strategy_target(render_architecture_tests)
    target_link_libraries(render_architecture_tests PRIVATE strategy_render)
    add_test(NAME render_architecture COMMAND render_architecture_tests)

    add_executable(character_traversal_tests tests/CharacterTraversalTests.cpp)
    strategy_target(character_traversal_tests)
    target_link_libraries(character_traversal_tests PRIVATE strategy_simulation)
    add_test(NAME character_traversal COMMAND character_traversal_tests)
    set_tests_properties(character_traversal PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(visibility_grid_tests tests/VisibilityGridTests.cpp)
    strategy_target(visibility_grid_tests)
    target_link_libraries(visibility_grid_tests PRIVATE strategy_simulation strategy_persistence)
    add_test(NAME world_visibility COMMAND visibility_grid_tests)
    set_tests_properties(world_visibility PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    add_executable(session_move_placement_tests tests/SessionMovePlacementTests.cpp)
    strategy_target(session_move_placement_tests)
    target_link_libraries(session_move_placement_tests PRIVATE strategy_simulation)
    add_test(NAME session_move_placement COMMAND session_move_placement_tests)
    set_tests_properties(session_move_placement PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

    set(STRATEGY_TEST_TARGETS
        order_overlay_tests
        unit_movement_tests
        tactical_order_tests
        formation_tests
        session_move_placement_tests
        visibility_grid_tests
        character_traversal_tests
        terrain_v2_tests
        terrain_v2_session_tests
        terrain_v2_opening_tests
        terrain_tests
        game_system_tests
        camera_tests
        resource_delivery_tests
        drone_reliability_tests
        power_grid_system_tests
        power_placement_tests
        key_bindings_tests
        construction_queue_tests
        spatial_shape_tests
        vegetation_tests
        resource_field_generation_tests
        opening_generation_tests
        map_generation_audit_tests
        entity_hud_model_tests
        scaffold_geometry_tests
        building_placement_tests
        placement_planning_tests
        terrain_grading_tests
        satellite_tests
        definition_registry_tests
        persistence_tests
        asset_import_tests
        particle_effect_definition_tests
        particle_system_tests
        state_stack_tests
        renderer_integration_tests
        resource_site_tests
        render_architecture_tests
    )
    foreach(TEST_TARGET IN LISTS STRATEGY_TEST_TARGETS)
        target_sources(${TEST_TARGET} PRIVATE tests/TestMain.cpp)
    endforeach()
endif()
