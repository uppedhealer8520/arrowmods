#[cfg(test)]
mod tests {
    use crate::cycle::CycleState;
    use crate::path::PathHot;
    use crate::serialization::{deserialize_state, serialize_state};
    use crate::state::GraphState;

    #[test]
    fn test_tick_past_u32_max() {
        let mut state = GraphState::new();
        state.tick = 5_000_000_000u64; // > 2^32 (4_294_967_296)
        assert_eq!(state.tick, 5_000_000_000u64);
    }

    #[test]
    fn test_cycle_past_u32_max() {
        let mut cycle = CycleState::new(0, 5);
        let tick = 10_000_000_000u64;
        cycle.write_bit(tick, 0);
        assert!(cycle.get_bit(tick, 0));
        assert!(!cycle.get_bit(tick + 1, 0));
        assert!(cycle.get_bit(tick + 5, 0));
    }

    #[test]
    fn test_path_past_u32_max() {
        let (mut path, mut cold) = PathHot::new_pair(0, 0, 10, 0, 1, None);
        let tick = 10_000_000_000u64;
        path.push_pulse(&mut cold, tick, tick + 2);
        assert!(path.is_signal_active_at(&mut cold, tick + 1, 0));
        assert!(!path.is_signal_active_at(&mut cold, tick + 3, 0));
    }

    #[test]
    fn test_serialization_roundtrip_large_tick() {
        let mut state = GraphState::new();
        state.tick = 8_000_000_000u64;
        let bytes = serialize_state(&state);
        let mut restored = GraphState::new();
        deserialize_state(&mut restored, &bytes);
        assert_eq!(restored.tick, 8_000_000_000u64);
    }
}

#[cfg(test)]
mod builder_tests {
    use crate::compiler::GraphCompiler;
    use crate::consts::*;
    use crate::mock::MockWorld;
    use crate::state::GraphState;
    use crate::sync::GraphSync;

    #[test]
    fn test_mock_world_simulation_and_sync() {
        let mut world = MockWorld::new();
        // Place SOURCE at (0, 0) local 0
        world.set_arrow(0, 0, 0, 2, 0, false, 0);
        // Place PATH at (0, 1) local 16 pointing UP
        world.set_arrow(0, 0, 16, 1, 0, false, 0);

        let mut compiler = GraphCompiler::new();
        let mut state = GraphState::new();

        assert!(compiler.compile(&world, &mut state).is_ok());
        assert_eq!(compiler.cell_map.len(), 2);

        // Run simulation ticks: tick 1 activates SOURCE, tick 2 propagates to PATH
        state.run_ticks_fast(1);
        state.run_ticks_fast(1);
        let updated =
            GraphSync::sync_signals_to_world(&mut world, &mut state, compiler.chunk_count);
        assert_eq!(updated, 2);

        // Check that PATH received signal
        let chunk = world.chunks.get(&(0, 0)).unwrap();
        assert_eq!(chunk.arrows[0].signal, 1);
        assert_eq!(chunk.arrows[16].signal, 1);
    }

    #[test]
    fn test_button_click_and_impulse() {
        let mut world = MockWorld::new();
        // Key (21) at (0, 0) pointing DOWN (rot 2) toward (0, 1)
        world.set_arrow(0, 0, 0, 21, 2, false, 0);
        // Wire at (0, 1)
        world.set_arrow(0, 0, 16, 1, 2, false, 0);

        let mut compiler = GraphCompiler::new();
        let mut state = GraphState::new();

        assert!(compiler.compile(&world, &mut state).is_ok());

        // Click button
        world.click_button(0, 0, 0);
        GraphSync::sync_buttons_from_world(&world, &mut state, &compiler.button_cells);

        // State should now have button active
        let btn_node = compiler.cell_map[&(0, 0)].node_idx;
        assert_eq!(state.nodes[btn_node as usize].signal, NODE_SIGNAL_ACTIVE);

        // Run 1 tick: button turns off, wire turns on
        state.run_ticks_fast(1);
        GraphSync::sync_signals_to_world(&mut world, &mut state, compiler.chunk_count);

        let wire_node = compiler.cell_map[&(0, 1)].node_idx;
        assert_eq!(state.nodes[wire_node as usize].signal, NODE_SIGNAL_ACTIVE);
        assert_eq!(state.nodes[btn_node as usize].signal, NODE_SIGNAL_NONE);
    }

    #[test]
    fn test_directional_button_click_and_hold() {
        let mut world = MockWorld::new();
        // Directional button at (0, 0)
        world.set_arrow(0, 0, 0, 24, 0, false, 0);
        // Wire at (0, 1)
        world.set_arrow(0, 0, 16, 1, 0, false, 0);

        let mut compiler = GraphCompiler::new();
        let mut state = GraphState::new();

        assert!(compiler.compile(&world, &mut state).is_ok());

        // Hold directional button
        world.set_held(0, 0, 0, true);
        GraphSync::sync_buttons_from_world(&world, &mut state, &compiler.button_cells);

        let btn_node = compiler.cell_map[&(0, 0)].node_idx;
        assert_eq!(state.nodes[btn_node as usize].signal, NODE_SIGNAL_ACTIVE);

        // Run 1 tick: button stays active while held
        state.run_ticks_fast(1);
        GraphSync::sync_buttons_from_world(&world, &mut state, &compiler.button_cells);
        assert_eq!(state.nodes[btn_node as usize].signal, NODE_SIGNAL_ACTIVE);

        // Release hold
        world.set_held(0, 0, 0, false);
        state.run_ticks_fast(1);
        GraphSync::sync_buttons_from_world(&world, &mut state, &compiler.button_cells);
        state.run_ticks_fast(1);
        assert_eq!(state.nodes[btn_node as usize].signal, NODE_SIGNAL_NONE);
    }

    #[test]
    fn test_graph_state_reset_matches_extension_clear() {
        let mut world = MockWorld::new();
        // Place SOURCE at (0, 0)
        world.set_arrow(0, 0, 0, 2, 0, false, 0);
        // Place PATH at (0, 1)
        world.set_arrow(0, 0, 16, 1, 0, false, 0);

        let mut compiler = GraphCompiler::new();
        let mut state = GraphState::new();

        assert!(compiler.compile(&world, &mut state).is_ok());

        // Run 2 ticks so signals propagate
        state.run_ticks_fast(2);
        assert_eq!(
            state.nodes[compiler.cell_map[&(0, 0)].node_idx as usize].signal,
            NODE_SIGNAL_ACTIVE
        );
        assert_eq!(
            state.nodes[compiler.cell_map[&(0, 1)].node_idx as usize].signal,
            NODE_SIGNAL_ACTIVE
        );

        // Perform reset (same as 'N' key press in GraphDLC extension)
        state.reset();

        // All signals must be cleared
        for node in &state.nodes {
            assert_eq!(node.signal, NODE_SIGNAL_NONE);
            assert_eq!(node.last_signal, NODE_SIGNAL_NONE);
            assert_eq!(node.signals_count, 0);
            assert_eq!(node.blocked_count, 0);
        }

        // Only entry points (SOURCE) should be requeued into changed_nodes!
        assert_eq!(state.changed_nodes.len(), 1);
        let src_node_idx = compiler.cell_map[&(0, 0)].node_idx;
        assert_eq!(state.changed_nodes[0], src_node_idx);
        assert_eq!(
            state.nodes[src_node_idx as usize].flags & FLAG_IS_UPDATED,
            FLAG_IS_UPDATED
        );
    }

    #[test]
    fn test_correct_arrow_signal_colors_rendered() {
        let mut world = MockWorld::new();
        // NOT arrow (arrow_type 15) at (0, 0)
        world.set_arrow(0, 0, 0, 15, 0, false, 0);
        // BLUE arrow (arrow_type 10) at (0, 1)
        world.set_arrow(0, 0, 16, 10, 0, false, 0);

        let mut compiler = GraphCompiler::new();
        let mut state = GraphState::new();

        assert!(compiler.compile(&world, &mut state).is_ok());

        // NOT arrow is an entry point, turns ON (active)
        state.run_ticks_fast(1);
        let updated =
            GraphSync::sync_signals_to_world(&mut world, &mut state, compiler.chunk_count);
        assert!(updated > 0);

        // Verify that NOT arrow received YELLOW color (3), not RED (1)!
        let chunk = world.chunks.get(&(0, 0)).unwrap();
        assert_eq!(chunk.arrows[0].signal, ARROW_SIGNAL_YELLOW);
    }

    fn set_global_arrow(
        world: &mut MockWorld,
        gx: i32,
        gy: i32,
        arrow_type: u8,
        rotation: u8,
        flipped: bool,
        signal: u8,
        extra: u16,
    ) {
        let cx = gx.div_euclid(16);
        let cy = gy.div_euclid(16);
        let lx = gx.rem_euclid(16) as usize;
        let ly = gy.rem_euclid(16) as usize;
        let local_idx = ly * 16 + lx;
        world.set_arrow(cx, cy, local_idx, arrow_type, rotation, flipped, signal);
        if let Some(chunk) = world.chunks.get_mut(&(cx, cy)) {
            chunk.arrows[local_idx].extra = extra;
        }
    }

    fn assert_tick_equivalence(
        world: &MockWorld,
        ticks: usize,
        expect_paths: bool,
        expect_cycles: bool,
    ) {
        let mut comp_opt = GraphCompiler::new();
        let mut state_opt = GraphState::new();
        comp_opt.compile(world, &mut state_opt).unwrap();

        let mut comp_raw = GraphCompiler::new();
        comp_raw.optimization_enabled = false;
        let mut state_raw = GraphState::new();
        comp_raw.compile(world, &mut state_raw).unwrap();

        if expect_paths {
            assert!(state_opt.has_paths, "expected Path compression to activate");
        }
        if expect_cycles {
            assert!(
                state_opt.has_cycles,
                "expected Cycle compression to activate"
            );
        }

        for t in 0..ticks {
            for (&pos, opt_cell) in &comp_opt.cell_map {
                let raw_cell = &comp_raw.cell_map[&pos];
                let s_opt = state_opt.get_node_signal(opt_cell.node_idx);
                let s_raw = state_raw.get_node_signal(raw_cell.node_idx);
                assert_eq!(
                    s_opt, s_raw,
                    "Mismatch at tick {} pos {:?} (arrow_type {}): opt={} vs raw={}",
                    t, pos, opt_cell.arrow_type, s_opt, s_raw
                );
            }
            state_opt.run_ticks_fast(1);
            state_raw.run_ticks_fast(1);
        }
    }

    #[test]
    fn test_equivalence_path_compression_and_detector_chain() {
        let mut world = MockWorld::new();
        // Pulse generator (9) at (0, 0) feeding a 12-node wire + detector + splitter tree
        set_global_arrow(&mut world, 0, 0, 9, 1, false, 0, 0);
        // Wire going right: (1,0) .. (6,0)
        for x in 1..=6 {
            set_global_arrow(&mut world, x, 0, 1, 1, false, 0, 0);
        }
        // Detector at (7, 0) pointing right (detects (6,0) behind it)
        set_global_arrow(&mut world, 7, 0, 5, 1, false, 0, 0);
        // L-splitter at (8, 0) pointing right (outputs to (9,0) and (8,1))
        set_global_arrow(&mut world, 8, 0, 7, 1, false, 0, 0);
        // Branch A: (9,0)..(12,0) -> Light bulb 27 at (13,0)
        for x in 9..=12 {
            set_global_arrow(&mut world, x, 0, 1, 1, false, 0, 0);
        }
        set_global_arrow(&mut world, 13, 0, 27, 0, false, 0, 6);
        // Branch B: (8,1)..(8,4) pointing down (rot 2) -> Light bulb 28 at (8,5) -> Arrow at (8,6)
        for y in 1..=4 {
            set_global_arrow(&mut world, 8, y, 1, 2, false, 0, 0);
        }
        set_global_arrow(&mut world, 8, 5, 28, 2, false, 0, 4);
        set_global_arrow(&mut world, 8, 6, 1, 2, false, 0, 0);

        assert_tick_equivalence(&world, 200, true, false);
    }

    #[test]
    fn test_equivalence_cycle_compression_write_xor_clear_read() {
        let mut world = MockWorld::new();
        // 8-node ring at y=0..1, x=2..5:
        // Top row (y=0): (2,0)->(3,0)->(4,0)->(5,0) rot 1 (RIGHT), (5,0) rot 2 (DOWN)
        set_global_arrow(&mut world, 2, 0, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 3, 0, 17, 1, false, 0, 0); // XOR gate in ring!
        set_global_arrow(&mut world, 4, 0, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 5, 0, 1, 2, false, 0, 0);
        // Bottom row (y=1): (5,1)->(4,1)->(3,1)->(2,1) rot 3 (LEFT), (2,1) rot 0 (UP)
        set_global_arrow(&mut world, 5, 1, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 4, 1, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 3, 1, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 2, 1, 1, 0, false, 0, 0);

        // WRITE head: Pulse generator (9) at (3, -2) -> Arrow (1) at (3, -1) rot 2 (DOWN) into (3, 0) XOR
        set_global_arrow(&mut world, 3, -2, 9, 2, false, 0, 0);
        set_global_arrow(&mut world, 3, -1, 1, 2, false, 0, 0);

        // CLEAR head: Pulse generator (9) at (2, 3) -> Blocker (3) at (2, 2) rot 0 (UP) into (2, 1)
        set_global_arrow(&mut world, 2, 3, 9, 0, false, 0, 0);
        set_global_arrow(&mut world, 2, 2, 3, 0, false, 0, 0);

        // READ head: T-splitter at (2,0)? No, (2,1) goes UP to (2,0). Let's read from (4,0) using a Detector at (4,-1) -> AND at (4,-2)
        // Wait: Detector at (4, -1) rot 0 (UP) detects (4, 0) behind it!
        // And Source (2) at (3, -2)? No, AND gate at (4, -2) needs >=2 signals, let's feed it from Detector (4, -1) and Source (2) at (5, -2)
        set_global_arrow(&mut world, 4, -1, 5, 0, false, 0, 0);
        set_global_arrow(&mut world, 4, -2, 16, 0, false, 0, 0);
        set_global_arrow(&mut world, 5, -2, 2, 3, false, 0, 0);
        // Output chain from AND gate: (4,-3)..(4,-6)
        for y in (-6..=-3).rev() {
            set_global_arrow(&mut world, 4, y, 1, 0, false, 0, 0);
        }

        assert_tick_equivalence(&world, 220, true, true);
    }

    #[test]
    fn test_light_bulb_custom_colors_27_and_28() {
        let mut world = MockWorld::new();
        // Source at (0, 0) -> Light bulb 28 at (1, 0) (extra=4 GREEN) -> Light bulb 27 at (2, 0) (extra=6 PURPLE)
        set_global_arrow(&mut world, 0, 0, 2, 1, false, 0, 0);
        set_global_arrow(&mut world, 1, 0, 28, 1, false, 0, 4);
        set_global_arrow(&mut world, 2, 0, 27, 0, false, 0, 6);

        let mut comp = GraphCompiler::new();
        let mut state = GraphState::new();
        comp.compile(&world, &mut state).unwrap();

        state.run_ticks_fast(4);
        GraphSync::sync_signals_to_world(&mut world, &mut state, comp.chunk_count);

        let c = world.chunks.get(&(0, 0)).unwrap();
        assert_eq!(c.arrows[1].signal, 4);
        assert_eq!(c.arrows[2].signal, 6);
    }

    #[test]
    fn test_incremental_edit_and_resync_signals() {
        let mut world = MockWorld::new();
        set_global_arrow(&mut world, 0, 0, 2, 1, false, 0, 0);
        for x in 1..=6 {
            set_global_arrow(&mut world, x, 0, 1, 1, false, 0, 0);
        }

        let mut comp = GraphCompiler::new();
        let mut state = GraphState::new();
        comp.compile(&world, &mut state).unwrap();
        assert!(state.has_paths);

        state.run_ticks_fast(10);
        GraphSync::sync_signals_to_world(&mut world, &mut state, comp.chunk_count);
        assert_eq!(world.chunks[&(0, 0)].arrows[6].signal, ARROW_SIGNAL_RED);

        // Incremental edit: add another arrow at (7, 0)
        set_global_arrow(&mut world, 7, 0, 1, 1, false, 0, 0);
        comp.compile(&world, &mut state).unwrap();
        state.run_ticks_fast(2);
        GraphSync::sync_signals_to_world(&mut world, &mut state, comp.chunk_count);
        assert_eq!(world.chunks[&(0, 0)].arrows[7].signal, ARROW_SIGNAL_RED);

        // Simulate restore_snapshot: clear world signals to 0 and resync
        for chunk in world.chunks.values_mut() {
            for a in &mut chunk.arrows {
                a.signal = 0;
            }
        }
        comp.resync_signals_from_world(&world, &mut state).unwrap();
        assert_eq!(
            state.get_node_signal(comp.cell_map[&(7, 0)].node_idx),
            NODE_SIGNAL_NONE
        );

        // And reset() clears everything cleanly
        state.reset();
        assert_eq!(
            state.get_node_signal(comp.cell_map[&(7, 0)].node_idx),
            NODE_SIGNAL_NONE
        );
        assert_eq!(state.changed_nodes.len(), 1);
    }

    #[test]
    fn test_async_discovery_and_deferred_apply_equivalence() {
        let mut world = MockWorld::new();
        // Source -> 8-arrow path -> 4-arrow cycle with read head -> 4-arrow tail
        set_global_arrow(&mut world, 0, 0, 2, 1, false, 0, 0);
        for x in 1..=8 {
            set_global_arrow(&mut world, x, 0, 1, 1, false, 0, 0);
        }
        // Simple 4-node cycle: (9,0)->(10,0)->(10,1)->(9,1)->(9,0)
        set_global_arrow(&mut world, 9, 0, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 10, 0, 1, 2, false, 0, 0);
        set_global_arrow(&mut world, 10, 1, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 9, 1, 1, 0, false, 0, 0);
        // Read head off (10,0) -> (11,0) AND gate (type 10) -> (12,0) bulb
        set_global_arrow(&mut world, 11, 0, 10, 1, false, 0, 0);
        set_global_arrow(&mut world, 12, 0, 27, 0, false, 0, 0);

        let mut comp_ref = GraphCompiler::new();
        comp_ref.optimization_enabled = false;
        let mut state_ref = GraphState::new();
        comp_ref.compile(&world, &mut state_ref).unwrap();

        let mut comp_async = GraphCompiler::new();
        comp_async.async_optimization = true;
        let mut state_async = GraphState::new();
        comp_async.compile(&world, &mut state_async).unwrap();
        assert!(!state_async.has_paths && !state_async.has_cycles);

        // Snapshot before ticking (simulating background thread)
        let snapshot = comp_async.create_topology_snapshot(1, &state_async);
        let plan = crate::GraphOptimizer::discover_all(&snapshot);
        assert!(plan.paths.len() >= 1);

        // Run 5 uncompressed ticks while "background thread" is running
        state_ref.run_ticks_fast(5);
        state_async.run_ticks_fast(5);

        // Apply plan mid-flight while pulses are inside the path/cycle
        comp_async.apply_optimization_plan(&mut state_async, plan);
        assert!(state_async.has_paths);

        // Verify tick-for-tick equivalence for the next 40 ticks
        for tick in 6..=45 {
            state_ref.run_ticks_fast(1);
            state_async.run_ticks_fast(1);
            for (&pos, info_ref) in &comp_ref.cell_map {
                let info_async = &comp_async.cell_map[&pos];
                let sig_ref = state_ref.get_node_signal(info_ref.node_idx);
                let sig_async = state_async.get_node_signal(info_async.node_idx);
                assert_eq!(
                    sig_ref, sig_async,
                    "mismatch at tick {} pos {:?}",
                    tick, pos
                );
            }
        }
    }

    #[test]
    fn test_map_replace_clears_old_nodes_and_no_duplicate_paths() {
        let mut big = MockWorld::new();
        set_global_arrow(&mut big, 0, 0, 2, 1, false, 0, 0);
        for x in 1..=20 {
            set_global_arrow(&mut big, x, 0, 1, 1, false, 0, 0);
        }

        let mut comp = GraphCompiler::new();
        comp.async_optimization = true;
        let mut state = GraphState::new();
        comp.compile(&big, &mut state).unwrap();
        assert_eq!(state.nodes.len(), 21);

        // Apply the same optimization plan twice: must not duplicate paths
        let snap = comp.create_topology_snapshot(1, &state);
        let plan1 = crate::GraphOptimizer::discover_all(&snap);
        let plan2 = plan1.clone();
        let expected_paths = plan1.paths.len();
        comp.apply_optimization_plan(&mut state, plan1);
        comp.apply_optimization_plan(&mut state, plan2);
        assert_eq!(
            comp.optimizer.paths.iter().filter(|p| p.is_some()).count(),
            expected_paths
        );

        // Replace with a small 3-arrow map in the same compiler/state
        let mut small = MockWorld::new();
        set_global_arrow(&mut small, 0, 0, 2, 1, false, 0, 0);
        set_global_arrow(&mut small, 1, 0, 1, 1, false, 0, 0);
        set_global_arrow(&mut small, 2, 0, 27, 0, false, 0, 0);
        comp.compile(&small, &mut state).unwrap();
        assert_eq!(state.nodes.len(), 3);
        assert_eq!(comp.cell_map.len(), 3);
        assert_eq!(comp.chunk_count, 1);
    }

    #[test]
    fn test_detector_reading_from_blocker_turns_on_and_off() {
        let mut world = MockWorld::new();
        // Impulse (type 9, rot 1 -> right) powers blocker (type 3, rot 1 -> right) at (1, 0)
        // Detector (type 5, rot 2 -> down) sits at (1, -1) with its back at (1, 0)??
        // Wait: canonical rot 0 is UP (-y), rot 2 is DOWN (+y), so back of rot 0 is (x, y+1).
        // Put detector at (1, -1) with rot 0 (pointing UP, back at (1, 0) = blocker!).
        set_global_arrow(&mut world, 0, 0, 9, 1, false, 0, 0);
        set_global_arrow(&mut world, 1, 0, 3, 1, false, 0, 0);
        set_global_arrow(&mut world, 1, -1, 5, 0, false, 0, 0);

        let mut comp = GraphCompiler::new();
        let mut state = GraphState::new();
        comp.compile(&world, &mut state).unwrap();

        let blocker_idx = comp.cell_map[&(1, 0)].node_idx;
        let detector_idx = comp.cell_map[&(1, -1)].node_idx;

        let mut saw_on = false;
        let mut saw_off_after_on = false;
        for _ in 0..8 {
            state.run_ticks_fast(1);
            let b_sig = state.get_node_signal(blocker_idx);
            let d_sig = state.get_node_signal(detector_idx);
            if d_sig == NODE_SIGNAL_ACTIVE {
                saw_on = true;
            } else if saw_on && b_sig == NODE_SIGNAL_NONE && d_sig == NODE_SIGNAL_NONE {
                saw_off_after_on = true;
            }
        }
        assert!(saw_on, "detector reading from blocker never turned ON");
        assert!(
            saw_off_after_on,
            "detector reading from blocker stayed ON after blocker turned OFF"
        );
    }

    #[test]
    fn test_detector_ignores_normal_signal_from_side() {
        let mut world = MockWorld::new();
        // Source (type 2, rot 1 -> right) sends signal into the SIDE of detector (type 5, rot 0 -> up)
        // Behind the detector (at (1, 1)) is empty, so detector must stay OFF.
        set_global_arrow(&mut world, 0, 0, 2, 1, false, 0, 0);
        set_global_arrow(&mut world, 1, 0, 5, 0, false, 0, 0);

        let mut comp = GraphCompiler::new();
        let mut state = GraphState::new();
        comp.compile(&world, &mut state).unwrap();

        let detector_idx = comp.cell_map[&(1, 0)].node_idx;
        state.run_ticks_fast(10);
        assert_eq!(state.get_node_signal(detector_idx), NODE_SIGNAL_NONE);
    }

    #[test]
    fn test_music_29_and_logger_34_arrows() {
        let mut world = MockWorld::new();
        // Impulse generator (9) at (0, 0) -> wire chain (1,0)..(4,0) -> Music (29) at (5,0)
        // Arrow (1) at (6,0) must NOT receive signal from Music (29).
        set_global_arrow(&mut world, 0, 0, 9, 1, false, 0, 0);
        for x in 1..=4 {
            set_global_arrow(&mut world, x, 0, 1, 1, false, 0, 0);
        }
        set_global_arrow(&mut world, 5, 0, 29, 1, false, 0, 0x0102);
        set_global_arrow(&mut world, 6, 0, 1, 1, false, 0, 0);

        // Down branch from impulse (0, 0) -> wire chain (0,1)..(0,4) -> Logger (34) at (0,5)
        // Arrow (1) at (0,6) must NOT receive signal from Logger (34).
        for y in 1..=4 {
            set_global_arrow(&mut world, 0, y, 1, 2, false, 0, 0);
        }
        set_global_arrow(&mut world, 0, 5, 34, 2, false, 0, 0);
        set_global_arrow(&mut world, 0, 6, 1, 2, false, 0, 0);

        // Left branch from impulse (0, 0) -> wire chain (-1,0)..(-2,0) -> Logger variant (42) at (-3,0)
        set_global_arrow(&mut world, -1, 0, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, -2, 0, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, -3, 0, 42, 3, false, 0, 0);
        set_global_arrow(&mut world, -4, 0, 1, 3, false, 0, 0);

        // Up branch from impulse (0, 0) -> wire chain (0,-1)..(0,-2) -> Logger variant (43) at (0,-3)
        set_global_arrow(&mut world, 0, -1, 1, 0, false, 0, 0);
        set_global_arrow(&mut world, 0, -2, 1, 0, false, 0, 0);
        set_global_arrow(&mut world, 0, -3, 43, 0, false, 0, 0);
        set_global_arrow(&mut world, 0, -4, 1, 0, false, 0, 0);

        assert_tick_equivalence(&world, 80, true, false);

        // Also verify rendered signal color is ARROW_SIGNAL_PURPLE (6) when active and 0 when inactive
        let mut comp = GraphCompiler::new();
        let mut state = GraphState::new();
        comp.compile(&world, &mut state).unwrap();

        // Verify music_cells tracks type 29 with its extra value
        assert_eq!(comp.music_cells.len(), 1);
        assert_eq!(comp.music_cells[0].global_x, 5);
        assert_eq!(comp.music_cells[0].global_y, 0);
        assert_eq!(comp.music_cells[0].extra, 0x0102);

        let mut saw_music_on = false;
        let mut saw_music_off_after_on = false;
        let mut saw_logger_on = false;
        let mut saw_logger_off_after_on = false;
        let mut saw_l42_on = false;
        let mut saw_l42_off_after_on = false;
        let mut saw_l43_on = false;
        let mut saw_l43_off_after_on = false;
        let music_after = comp.cell_map[&(6, 0)].node_idx;
        let logger_after = comp.cell_map[&(0, 6)].node_idx;
        let l42_after = comp.cell_map[&(-4, 0)].node_idx;
        let l43_after = comp.cell_map[&(0, -4)].node_idx;

        for _ in 0..40 {
            state.run_ticks_fast(1);
            GraphSync::sync_signals_to_world(&mut world, &mut state, comp.chunk_count);
            let m_sig = world.chunks[&(0, 0)].arrows[5].signal;
            let l_sig = world.chunks[&(0, 0)].arrows[5 * 16].signal;
            let l42_sig = world.chunks[&(-1, 0)].arrows[13].signal;
            let l43_sig = world.chunks[&(0, -1)].arrows[13 * 16].signal;
            if m_sig == ARROW_SIGNAL_PURPLE {
                saw_music_on = true;
            } else if saw_music_on && m_sig == ARROW_SIGNAL_NONE {
                saw_music_off_after_on = true;
            } else {
                assert_eq!(m_sig, ARROW_SIGNAL_NONE);
            }
            if l_sig == ARROW_SIGNAL_PURPLE {
                saw_logger_on = true;
            } else if saw_logger_on && l_sig == ARROW_SIGNAL_NONE {
                saw_logger_off_after_on = true;
            } else {
                assert_eq!(l_sig, ARROW_SIGNAL_NONE);
            }
            if l42_sig == ARROW_SIGNAL_PURPLE {
                saw_l42_on = true;
            } else if saw_l42_on && l42_sig == ARROW_SIGNAL_NONE {
                saw_l42_off_after_on = true;
            } else {
                assert_eq!(l42_sig, ARROW_SIGNAL_NONE);
            }
            if l43_sig == ARROW_SIGNAL_PURPLE {
                saw_l43_on = true;
            } else if saw_l43_on && l43_sig == ARROW_SIGNAL_NONE {
                saw_l43_off_after_on = true;
            } else {
                assert_eq!(l43_sig, ARROW_SIGNAL_NONE);
            }
            assert_eq!(state.get_node_signal(music_after), NODE_SIGNAL_NONE);
            assert_eq!(state.get_node_signal(logger_after), NODE_SIGNAL_NONE);
            assert_eq!(state.get_node_signal(l42_after), NODE_SIGNAL_NONE);
            assert_eq!(state.get_node_signal(l43_after), NODE_SIGNAL_NONE);
        }
        assert!(saw_music_on && saw_music_off_after_on);
        assert!(saw_logger_on && saw_logger_off_after_on);
        assert!(saw_l42_on && saw_l42_off_after_on);
        assert!(saw_l43_on && saw_l43_off_after_on);

        // Incremental edit: update music extra and verify music_cells updates
        set_global_arrow(&mut world, 5, 0, 29, 1, false, 0, 0x0304);
        comp.compile(&world, &mut state).unwrap();
        assert_eq!(comp.music_cells.len(), 1);
        assert_eq!(comp.music_cells[0].extra, 0x0304);

        // Incremental remove: remove music arrow and verify music_cells clears
        set_global_arrow(&mut world, 5, 0, 0, 0, false, 0, 0);
        comp.compile(&world, &mut state).unwrap();
        assert!(comp.music_cells.is_empty());
    }

    #[test]
    fn test_equivalence_complex_cycles_write_after_read_write_clear_dual_head() {
        let mut world = MockWorld::new();
        // 8-node ring at y=0..1, x=2..5:
        // (2,0)->(3,0)->(4,0)->(5,0)->(5,1)->(4,1)->(3,1)->(2,1)->(2,0)
        set_global_arrow(&mut world, 2, 0, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 3, 0, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 4, 0, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 5, 0, 1, 2, false, 0, 0);
        set_global_arrow(&mut world, 5, 1, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 4, 1, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 3, 1, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 2, 1, 1, 0, false, 0, 0);

        // 1. READ head immediately before WRITE head (distance == 0 -> CYCLE_HEAD_FLAG_DEFER):
        //    Detector at (3, -1) pointing UP detects (3, 0), wait: for distance==0, AND must be adjacent to ring node!
        //    Put AND (16) directly at (3, -1) receiving from cycle node (3, 0) via... actually (3, 0) only points RIGHT.
        //    Instead make (3, 0) a splitter type 7 (UP+RIGHT): rot 1 (RIGHT) -> forward=(1,0)=(4,0), side=(0,1)=(3,1).
        //    Use flipped=true on type 7 rot 1 -> forward=(4,0), side=(3,-1)!
        set_global_arrow(&mut world, 3, 0, 7, 1, true, 0, 0);
        // READ head AND (16) at (3, -1) pointing UP (rot 0), fed by (3,0) AND Source (2) at (0, -1) -> Arrow (1) at (1,-1),(2,-1)
        set_global_arrow(&mut world, 3, -1, 16, 0, false, 0, 0);
        set_global_arrow(&mut world, 2, -1, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 1, -1, 2, 1, false, 0, 0);

        // 2. Dual-head WRITE head (splitter type 7 rot 2) at (4, -1) pointing DOWN into (4, 0) AND RIGHT/LEFT into external wire (3, -2)?
        //    Wait: rot 2 (DOWN), fwd=(1,0)->(4,1)? No, from (4,-1) rot 2: (1,0)->(4,0), (0,1)->(3,-1).
        //    Use flipped=true: fwd=(4,0), side=(5,-1).
        set_global_arrow(&mut world, 4, -1, 7, 2, true, 0, 0);
        set_global_arrow(&mut world, 5, -1, 1, 1, false, 0, 0); // external output of dual head
        set_global_arrow(&mut world, 6, -1, 1, 1, false, 0, 0);
        // Feed the dual-head WRITE head from a pulse generator at (4, -2)
        set_global_arrow(&mut world, 4, -2, 9, 2, false, 0, 0);

        // 3. CLEAR head (Blocker type 3) ALSO targeting (4, 0) from below? No, (4, 1) is below.
        //    Target (5, 0) with both a WRITE head and a CLEAR head:
        //    (6, 0) -> Arrow (1) rot 3 (LEFT) pointing into (5, 0), fed by Impulse (9) at (7, 0)
        set_global_arrow(&mut world, 6, 0, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 7, 0, 9, 3, false, 0, 0);
        //    (5, -1)? Already external wire. Let's put Blocker (3) at (4, 2) pointing UP (rot 0) into (4, 1)
        //    AND a WRITE head at (4, 2)? Only one cell can be at (4, 2).
        //    To put both WRITE and CLEAR on the same ring node (5, 1):
        //    (6, 1) -> Blocker (3) rot 3 (LEFT) into (5, 1), fed by Source? No, Delayed/Impulse at (7, 1)
        set_global_arrow(&mut world, 6, 1, 3, 3, false, 0, 0);
        set_global_arrow(&mut world, 7, 1, 9, 3, false, 0, 0);
        //    (5, 2) -> Arrow (1) rot 0 (UP) into (5, 1), fed by Impulse (9) at (5, 3)
        set_global_arrow(&mut world, 5, 2, 1, 0, false, 0, 0);
        set_global_arrow(&mut world, 5, 3, 9, 0, false, 0, 0);

        let mut comp_opt = GraphCompiler::new();
        let mut state_opt = GraphState::new();
        comp_opt.compile(&world, &mut state_opt).unwrap();

        let mut comp_raw = GraphCompiler::new();
        comp_raw.optimization_enabled = false;
        let mut state_raw = GraphState::new();
        comp_raw.compile(&world, &mut state_raw).unwrap();

        assert!(state_opt.has_cycles, "expected complex cycle compression");
        assert!(
            state_opt.has_complex_cycles,
            "expected has_complex_cycles == true"
        );

        for t in 0..220 {
            for (&pos, opt_cell) in &comp_opt.cell_map {
                let raw_cell = &comp_raw.cell_map[&pos];
                let s_opt = state_opt.get_node_signal(opt_cell.node_idx);
                let s_raw = state_raw.get_node_signal(raw_cell.node_idx);
                assert_eq!(
                    s_opt, s_raw,
                    "Complex cycle mismatch at tick {} pos {:?} (arrow_type {}): opt={} vs raw={}",
                    t, pos, opt_cell.arrow_type, s_opt, s_raw
                );
            }
            state_opt.run_ticks_fast(1);
            state_raw.run_ticks_fast(1);
        }

        // Dismantle and verify continued tick equivalence (confirms dual-head links restored)
        comp_opt.optimizer.dismantle_all(
            &mut state_opt,
            &comp_opt.adj_links,
            &comp_opt.adj_detectors,
        );
        for t in 220..250 {
            for (&pos, opt_cell) in &comp_opt.cell_map {
                let raw_cell = &comp_raw.cell_map[&pos];
                let s_opt = state_opt.get_node_signal(opt_cell.node_idx);
                let s_raw = state_raw.get_node_signal(raw_cell.node_idx);
                assert_eq!(
                    s_opt, s_raw,
                    "Post-dismantle mismatch at tick {} pos {:?} (arrow_type {}): opt={} vs raw={}",
                    t, pos, opt_cell.arrow_type, s_opt, s_raw
                );
            }
            state_opt.run_ticks_fast(1);
            state_raw.run_ticks_fast(1);
        }
    }

    #[test]
    fn test_local_incremental_edit_preserves_untouched_paths_and_cycles() {
        use crate::compiler::CompileOutcome;

        let mut world = MockWorld::new();
        // Path 1 at y = 0: Impulse (9) -> 6 wires -> lightbulb (27)
        set_global_arrow(&mut world, 0, 0, 9, 1, false, 0, 0);
        for x in 1..=6 {
            set_global_arrow(&mut world, x, 0, 1, 1, false, 0, 0);
        }
        set_global_arrow(&mut world, 7, 0, 27, 0, false, 0, 1);

        // Path 2 at y = 10 (far away, must stay untouched): Impulse (9) -> 6 wires -> lightbulb (27)
        set_global_arrow(&mut world, 0, 10, 9, 1, false, 0, 0);
        for x in 1..=6 {
            set_global_arrow(&mut world, x, 10, 1, 1, false, 0, 0);
        }
        set_global_arrow(&mut world, 7, 10, 27, 0, false, 0, 2);

        // Cycle at y = 20..21 (far away, must stay untouched)
        set_global_arrow(&mut world, 2, 20, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 3, 20, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 4, 20, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 5, 20, 1, 2, false, 0, 0);
        set_global_arrow(&mut world, 5, 21, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 4, 21, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 3, 21, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 2, 21, 1, 0, false, 0, 0);
        set_global_arrow(&mut world, 3, 18, 9, 2, false, 0, 0);
        set_global_arrow(&mut world, 3, 19, 1, 2, false, 0, 0);

        let mut comp_opt = GraphCompiler::new();
        let mut state_opt = GraphState::new();
        comp_opt.compile(&world, &mut state_opt).unwrap();
        assert_eq!(comp_opt.last_compile_outcome, CompileOutcome::FullBuild);

        let mut comp_raw = GraphCompiler::new();
        comp_raw.optimization_enabled = false;
        let mut state_raw = GraphState::new();
        comp_raw.compile(&world, &mut state_raw).unwrap();

        let path2_node = comp_opt.cell_map[&(3, 10)].node_idx;
        let path2_idx_before = state_opt.cold_nodes[path2_node as usize].path_idx;
        assert!(state_opt.cold_nodes[path2_node as usize].is_in_path);

        let cycle_node = comp_opt.cell_map[&(4, 20)].node_idx;
        let cycle_idx_before = state_opt.cold_nodes[cycle_node as usize].cycle_idx;
        assert!(state_opt.cold_nodes[cycle_node as usize].is_in_cycle);

        state_opt.run_ticks_fast(30);
        state_raw.run_ticks_fast(30);

        // Edit ONLY Path 1: turn (7,0) into a wire (1) and add lightbulb (27) at (8,0)
        set_global_arrow(&mut world, 7, 0, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 8, 0, 27, 0, false, 0, 1);

        comp_opt.compile(&world, &mut state_opt).unwrap();
        assert_eq!(
            comp_opt.last_compile_outcome,
            CompileOutcome::IncrementalEdit
        );
        comp_raw.compile(&world, &mut state_raw).unwrap();

        // Untouched Path 2 and Cycle must keep exact same compressed indices
        assert!(state_opt.cold_nodes[path2_node as usize].is_in_path);
        assert_eq!(
            state_opt.cold_nodes[path2_node as usize].path_idx,
            path2_idx_before
        );
        assert!(state_opt.cold_nodes[cycle_node as usize].is_in_cycle);
        assert_eq!(
            state_opt.cold_nodes[cycle_node as usize].cycle_idx,
            cycle_idx_before
        );

        // Re-compressed Path 1 must include the new wire at (7,0)
        let new_wire_node = comp_opt.cell_map[&(7, 0)].node_idx;
        assert!(
            state_opt.cold_nodes[new_wire_node as usize].is_in_path,
            "edited Path 1 should be locally re-compressed"
        );

        // Verify unchanged compile returns CompileOutcome::Unchanged
        comp_opt.compile(&world, &mut state_opt).unwrap();
        assert_eq!(comp_opt.last_compile_outcome, CompileOutcome::Unchanged);

        // Tick-by-tick equivalence for 100 more ticks
        for t in 30..130 {
            for (&pos, opt_cell) in &comp_opt.cell_map {
                let raw_cell = &comp_raw.cell_map[&pos];
                let s_opt = state_opt.get_node_signal(opt_cell.node_idx);
                let s_raw = state_raw.get_node_signal(raw_cell.node_idx);
                assert_eq!(
                    s_opt, s_raw,
                    "Mismatch after local edit at tick {} pos {:?}: opt={} vs raw={}",
                    t, pos, s_opt, s_raw
                );
            }
            state_opt.run_ticks_fast(1);
            state_raw.run_ticks_fast(1);
        }
    }

    #[test]
    fn test_local_incremental_edit_closes_new_cycle_and_updates_detector() {
        let mut world = MockWorld::new();
        // Open 7/8 loop (missing bottom-left corner (2,1))
        set_global_arrow(&mut world, 2, 0, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 3, 0, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 4, 0, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 5, 0, 1, 2, false, 0, 0);
        set_global_arrow(&mut world, 5, 1, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 4, 1, 1, 3, false, 0, 0);
        set_global_arrow(&mut world, 3, 1, 1, 3, false, 0, 0);
        // WRITE head into (3,0)
        set_global_arrow(&mut world, 3, -2, 9, 2, false, 0, 0);
        set_global_arrow(&mut world, 3, -1, 1, 2, false, 0, 0);

        // Separate wire for detector test at y = 10
        set_global_arrow(&mut world, 0, 10, 9, 1, false, 0, 0);
        set_global_arrow(&mut world, 1, 10, 1, 1, false, 0, 0);
        set_global_arrow(&mut world, 2, 10, 1, 1, false, 0, 0);

        let mut comp_opt = GraphCompiler::new();
        let mut state_opt = GraphState::new();
        comp_opt.compile(&world, &mut state_opt).unwrap();
        assert!(!state_opt.has_cycles);

        let mut comp_raw = GraphCompiler::new();
        comp_raw.optimization_enabled = false;
        let mut state_raw = GraphState::new();
        comp_raw.compile(&world, &mut state_raw).unwrap();

        // Close the loop at (2,1) AND attach a detector at (2,9) reading from (2,10)
        set_global_arrow(&mut world, 2, 1, 1, 0, false, 0, 0);
        set_global_arrow(&mut world, 2, 9, 5, 0, false, 0, 0);

        comp_opt.compile(&world, &mut state_opt).unwrap();
        comp_raw.compile(&world, &mut state_raw).unwrap();

        assert!(
            state_opt.has_cycles,
            "expected local cycle discovery to compress newly closed loop"
        );

        let mut saw_det_on = false;
        for t in 0..120 {
            for (&pos, opt_cell) in &comp_opt.cell_map {
                let raw_cell = &comp_raw.cell_map[&pos];
                let s_opt = state_opt.get_node_signal(opt_cell.node_idx);
                let s_raw = state_raw.get_node_signal(raw_cell.node_idx);
                assert_eq!(
                    s_opt, s_raw,
                    "Mismatch at tick {} pos {:?}: opt={} vs raw={}",
                    t, pos, s_opt, s_raw
                );
                if pos == (2, 9) && s_opt == NODE_SIGNAL_ACTIVE {
                    saw_det_on = true;
                }
            }
            state_opt.run_ticks_fast(1);
            state_raw.run_ticks_fast(1);
        }
        assert!(saw_det_on, "locally attached detector never turned ON");
    }

    #[test]
    fn test_large_map_incremental_edit_is_fast() {
        let mut world = MockWorld::new();
        // 2,000 independent paths (each 5 wires long + source = 12,000 nodes)
        for i in 0..2000 {
            let base_y = i * 2;
            let base_x = 0;
            set_global_arrow(&mut world, base_x, base_y, 2, 1, false, 0, 0);
            for dx in 1..=5 {
                set_global_arrow(&mut world, base_x + dx, base_y, 1, 1, false, 0, 0);
            }
        }

        let mut comp = GraphCompiler::new();
        let mut state = GraphState::new();
        comp.compile(&world, &mut state).unwrap();
        assert_eq!(comp.cell_map.len(), 12000);
        let untouched_node = comp.cell_map[&(3, 1000)].node_idx;
        let untouched_path_idx = state.cold_nodes[untouched_node as usize].path_idx;
        assert!(state.cold_nodes[untouched_node as usize].is_in_path);

        let t0 = std::time::Instant::now();
        for step in 0..10 {
            // Place a single arrow far away from path 500
            set_global_arrow(&mut world, 20 + step, 0, 1, 1, false, 0, 0);
            comp.compile(&world, &mut state).unwrap();
        }
        let elapsed_ms = t0.elapsed().as_secs_f64() * 1000.0;
        assert!(
            elapsed_ms < 500.0,
            "10 incremental edits on 12k nodes took {:.2} ms (too slow!)",
            elapsed_ms
        );
        assert_eq!(
            state.cold_nodes[untouched_node as usize].path_idx,
            untouched_path_idx
        );
    }
}
