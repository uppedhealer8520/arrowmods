use crate::consts::*;
use crate::optimizer::{GraphOptimizer, OptimizationPlan, TopologySnapshot};
use crate::state::{GraphState, DEFAULT_NODE_COLD};
use crate::world::{ChunkView, WorldSource};
use std::collections::{HashMap, HashSet};

#[inline(always)]
pub fn hash_xy(x: i32, y: i32) -> u32 {
    let mut h = (x as u32).wrapping_mul(0x9e3779b1);
    h ^= (y as u32).wrapping_mul(0x85ebca6b);
    h ^= h >> 16;
    h = h.wrapping_mul(0x85ebca6b);
    h ^= h >> 13;
    h = h.wrapping_mul(0xc2b2ae35);
    h ^= h >> 16;
    h
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct UnsupportedArrow {
    pub arrow_type: u8,
    pub x: i32,
    pub y: i32,
}

pub fn arrow_to_node_type(arrow_type: u8) -> Option<u8> {
    match arrow_type {
        0 | 25 | 26 => Some(NODE_TYPE_EMPTY),
        // Pass-through & receive-only display/output/logger arrows (27, 28, 29, 34, 42, 43)
        1 | 6 | 7 | 8 | 10 | 11 | 12 | 13 | 14 | 27 | 28 | 29 | 34 | 42 | 43 => {
            Some(NODE_TYPE_PATH)
        }
        2 => Some(NODE_TYPE_SOURCE),
        3 => Some(NODE_TYPE_BLOCKER),
        4 => Some(NODE_TYPE_DELAY),
        5 => Some(NODE_TYPE_DETECTOR),
        9 => Some(NODE_TYPE_IMPULSE),
        15 => Some(NODE_TYPE_LOGIC_NOT),
        16 => Some(NODE_TYPE_LOGIC_AND),
        17 => Some(NODE_TYPE_LOGIC_XOR),
        18 => Some(NODE_TYPE_LATCH),
        19 => Some(NODE_TYPE_FLIP_FLOP),
        20 => Some(NODE_TYPE_RANDOM),
        21 => Some(NODE_TYPE_BUTTON),
        24 => Some(NODE_TYPE_DIRECTIONAL_BUTTON),
        _ => None,
    }
}

/// Convert engine node signal and arrow type/extra to the game's actual signal byte.
#[inline(always)]
pub fn arrow_signal_for_state(arrow_type: u8, extra: u16, signal: u8) -> u8 {
    match signal {
        NODE_SIGNAL_ACTIVE => {
            if arrow_type == 27 || arrow_type == 28 {
                let c = (extra & 0x0f) as u8;
                if c == 0 {
                    ARROW_SIGNAL_RED
                } else {
                    c
                }
            } else {
                let t = arrow_type as usize;
                if t < ACTIVE_SIGNALS.len() {
                    ACTIVE_SIGNALS[t]
                } else {
                    ARROW_SIGNAL_RED
                }
            }
        }
        NODE_SIGNAL_PENDING => ARROW_SIGNAL_BLUE,
        _ => ARROW_SIGNAL_NONE,
    }
}

/// Convert game arrow signal byte back into engine node signal.
#[inline(always)]
pub fn node_signal_from_arrow(arrow_type: u8, _extra: u16, arrow_signal: u8) -> u8 {
    if arrow_signal == ARROW_SIGNAL_NONE {
        return NODE_SIGNAL_NONE;
    }
    if (arrow_type == 4 || arrow_type == 9) && arrow_signal == ARROW_SIGNAL_BLUE {
        return NODE_SIGNAL_PENDING;
    }
    NODE_SIGNAL_ACTIVE
}

#[inline(always)]
pub fn is_entry_point(t: u8) -> bool {
    t == NODE_TYPE_SOURCE
        || t == NODE_TYPE_IMPULSE
        || t == NODE_TYPE_LOGIC_NOT
        || t == NODE_TYPE_BUTTON
        || t == NODE_TYPE_DIRECTIONAL_BUTTON
}

#[inline(always)]
pub fn is_additional_update(t: u8) -> bool {
    t == NODE_TYPE_DELAY
        || t == NODE_TYPE_IMPULSE
        || t == NODE_TYPE_FLIP_FLOP
        || t == NODE_TYPE_RANDOM
}

#[inline(always)]
pub fn is_requeue_type(t: u8) -> bool {
    t == NODE_TYPE_RANDOM || t == NODE_TYPE_BUTTON || t == NODE_TYPE_DIRECTIONAL_BUTTON
}

/// Steam binary canonical (forward, sideways) rotation transform:
/// - rot 0 (UP):    (x + s, y - fwd)
/// - rot 1 (RIGHT): (x + fwd, y + s)
/// - rot 2 (DOWN):  (x - s, y + fwd)
/// - rot 3 (LEFT):  (x - fwd, y - s)
#[inline(always)]
pub fn get_relative_pos(
    x: i32,
    y: i32,
    rotation: u8,
    flipped: bool,
    forward: i32,
    sideways: i32,
) -> (i32, i32) {
    let s = if flipped { -sideways } else { sideways };
    match rotation & 3 {
        0 => (x + s, y - forward),
        1 => (x + forward, y + s),
        2 => (x - s, y + forward),
        _ => (x - forward, y - s),
    }
}

/// Outgoing (forward, sideways) target offsets matching the Steam binary ArrowSpec table.
pub fn get_arrow_relations(arrow_type: u8) -> &'static [(i32, i32)] {
    match arrow_type {
        1 | 3 | 4 | 5 | 15 | 16 | 17 | 18 | 19 | 20 | 21 | 24 | 28 => &[(1, 0)],
        2 | 9 => &[(1, 0), (0, 1), (-1, 0), (0, -1)],
        6 => &[(1, 0), (-1, 0)],
        7 => &[(1, 0), (0, 1)],
        8 => &[(1, 0), (0, 1), (0, -1)],
        10 => &[(2, 0)],
        11 => &[(1, 1)],
        12 => &[(1, 0), (2, 0)],
        13 => &[(2, 0), (0, 1)],
        14 => &[(1, 0), (1, 1)],
        // Receive-only display/output/logger arrows
        27 | 29 | 34 | 42 | 43 => &[],
        _ => &[],
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct ArrowCellInfo {
    pub node_idx: u32,
    pub arrow_type: u8,
    pub rotation: u8,
    pub flipped: bool,
    pub extra: u16,
    pub chunk_idx: u32,
    pub local_idx: usize,
    pub global_x: i32,
    pub global_y: i32,
}

#[derive(Clone, Copy, Debug)]
pub struct ButtonCell {
    pub node_idx: u32,
    pub chunk_idx: u32,
    pub local_idx: usize,
    pub arrow_type: u8,
    pub global_x: i32,
    pub global_y: i32,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct MusicCell {
    pub node_idx: u32,
    pub extra: u16,
    pub global_x: i32,
    pub global_y: i32,
}

#[derive(Clone, Copy, PartialEq, Eq, Default, Debug)]
pub struct CompactCell {
    pub arrow_type: u8,
    pub rot_flip: u8,
    pub extra: u16,
}

impl CompactCell {
    #[inline(always)]
    fn from_raw(arrow_type: u8, rotation: u8, flipped: bool, extra: u16) -> Self {
        Self {
            arrow_type,
            rot_flip: (rotation & 3) | ((flipped as u8) << 2),
            extra,
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum CompileOutcome {
    Unchanged,
    IncrementalEdit,
    FullBuild,
}

#[derive(Default)]
pub struct BuilderScratch {
    pub scanned: HashMap<(i32, i32), (u8, u8, bool, u8, u16, u32, usize)>,
    pub removed: Vec<(i32, i32)>,
    pub added_or_modified: Vec<(i32, i32)>,
    pub changed_cells: Vec<((i32, i32), (u8, u8, bool, u8, u16, u32, usize))>,
    pub affected_positions: HashSet<(i32, i32)>,
    pub nodes_to_recalc: HashSet<u32>,
}

impl BuilderScratch {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn clear(&mut self) {
        self.scanned.clear();
        self.removed.clear();
        self.added_or_modified.clear();
        self.changed_cells.clear();
        self.affected_positions.clear();
        self.nodes_to_recalc.clear();
    }
}

pub struct GraphCompiler {
    pub cell_map: HashMap<(i32, i32), ArrowCellInfo>,
    pub chunk_map: HashMap<(i32, i32), u32>,
    pub chunk_cells: Vec<[CompactCell; 256]>,
    pub chunk_coords: Vec<(i32, i32)>,
    pub seen_chunks: Vec<bool>,
    pub chunk_count: usize,
    pub blocker_count: usize,
    pub last_compile_outcome: CompileOutcome,
    pub free_node_indices: Vec<u32>,
    pub button_cells: Vec<ButtonCell>,
    pub button_pos_map: HashMap<(i32, i32), u32>,
    pub music_cells: Vec<MusicCell>,
    pub adj_links: Vec<Vec<u32>>,
    pub adj_back_links: Vec<Vec<u32>>,
    pub adj_detectors: Vec<Vec<u32>>,
    pub optimizer: GraphOptimizer,
    pub optimization_enabled: bool,
    pub async_optimization: bool,
    pub scratch: BuilderScratch,
}

impl GraphCompiler {
    pub fn new() -> Self {
        Self {
            cell_map: HashMap::new(),
            chunk_map: HashMap::new(),
            chunk_cells: Vec::new(),
            chunk_coords: Vec::new(),
            seen_chunks: Vec::new(),
            chunk_count: 0,
            blocker_count: 0,
            last_compile_outcome: CompileOutcome::FullBuild,
            free_node_indices: Vec::new(),
            button_cells: Vec::new(),
            button_pos_map: HashMap::new(),
            music_cells: Vec::new(),
            adj_links: Vec::new(),
            adj_back_links: Vec::new(),
            adj_detectors: Vec::new(),
            optimizer: GraphOptimizer::new(),
            optimization_enabled: true,
            async_optimization: false,
            scratch: BuilderScratch::new(),
        }
    }

    pub fn create_topology_snapshot(&self, epoch: u64, state: &GraphState) -> TopologySnapshot {
        TopologySnapshot::from_state(
            epoch,
            state,
            &self.adj_links,
            &self.adj_back_links,
            &self.adj_detectors,
        )
    }

    pub fn apply_optimization_plan(&mut self, state: &mut GraphState, plan: OptimizationPlan) {
        if !self.optimizer.paths.is_empty() || !self.optimizer.cycles.is_empty() {
            self.optimizer
                .dismantle_all(state, &self.adj_links, &self.adj_detectors);
        }
        self.optimizer.apply_plan(state, plan);
    }

    pub fn clear(&mut self) {
        self.cell_map.clear();
        self.chunk_map.clear();
        self.chunk_cells.clear();
        self.chunk_coords.clear();
        self.seen_chunks.clear();
        self.chunk_count = 0;
        self.blocker_count = 0;
        self.last_compile_outcome = CompileOutcome::FullBuild;
        self.free_node_indices.clear();
        self.button_cells.clear();
        self.button_pos_map.clear();
        self.music_cells.clear();
        self.adj_links.clear();
        self.adj_back_links.clear();
        self.adj_detectors.clear();
        self.optimizer.clear();
        self.scratch.clear();
    }

    fn ensure_adj_capacity(&mut self, len: usize) {
        if self.adj_links.len() < len {
            self.adj_links.resize_with(len, Vec::new);
            self.adj_back_links.resize_with(len, Vec::new);
            self.adj_detectors.resize_with(len, Vec::new);
        }
    }

    fn set_adj_links(&mut self, u: u32, new_links: &[u32]) {
        let u_idx = u as usize;
        let old = std::mem::take(&mut self.adj_links[u_idx]);
        for old_v in old {
            let v_idx = old_v as usize;
            if v_idx < self.adj_back_links.len() && !self.adj_detectors[u_idx].contains(&old_v) {
                self.adj_back_links[v_idx].retain(|&x| x != u);
            }
        }
        self.adj_links[u_idx].extend_from_slice(new_links);
        for &new_v in new_links {
            let v_idx = new_v as usize;
            if v_idx < self.adj_back_links.len() && !self.adj_back_links[v_idx].contains(&u) {
                self.adj_back_links[v_idx].push(u);
            }
        }
    }

    fn set_adj_detectors(&mut self, u: u32, new_dets: &[u32]) {
        let u_idx = u as usize;
        let old = std::mem::take(&mut self.adj_detectors[u_idx]);
        for old_d in old {
            let d_idx = old_d as usize;
            if d_idx < self.adj_back_links.len() && !self.adj_links[u_idx].contains(&old_d) {
                self.adj_back_links[d_idx].retain(|&x| x != u);
            }
        }
        self.adj_detectors[u_idx].extend_from_slice(new_dets);
        for &new_d in new_dets {
            let d_idx = new_d as usize;
            if d_idx < self.adj_back_links.len() && !self.adj_back_links[d_idx].contains(&u) {
                self.adj_back_links[d_idx].push(u);
            }
        }
    }

    fn update_button_on_remove(&mut self, pos: (i32, i32), arrow_type: u8) {
        if arrow_type == 21 || arrow_type == 24 {
            self.button_pos_map.remove(&pos);
            if let Some(idx) = self
                .button_cells
                .iter()
                .position(|b| (b.global_x, b.global_y) == pos)
            {
                self.button_cells.swap_remove(idx);
            }
        }
    }

    fn update_button_on_upsert(&mut self, info: ArrowCellInfo) {
        let pos = (info.global_x, info.global_y);
        if info.arrow_type == 21 || info.arrow_type == 24 {
            self.button_pos_map.insert(pos, info.node_idx);
            let cell = ButtonCell {
                node_idx: info.node_idx,
                chunk_idx: info.chunk_idx,
                local_idx: info.local_idx,
                arrow_type: info.arrow_type,
                global_x: info.global_x,
                global_y: info.global_y,
            };
            if let Some(existing) = self
                .button_cells
                .iter_mut()
                .find(|b| (b.global_x, b.global_y) == pos)
            {
                *existing = cell;
            } else {
                self.button_cells.push(cell);
            }
        } else {
            self.button_pos_map.remove(&pos);
            if let Some(idx) = self
                .button_cells
                .iter()
                .position(|b| (b.global_x, b.global_y) == pos)
            {
                self.button_cells.swap_remove(idx);
            }
        }
    }

    fn update_music_on_remove(&mut self, pos: (i32, i32), arrow_type: u8) {
        if arrow_type == 29 {
            if let Some(idx) = self
                .music_cells
                .iter()
                .position(|m| (m.global_x, m.global_y) == pos)
            {
                self.music_cells.swap_remove(idx);
            }
        }
    }

    fn update_music_on_upsert(&mut self, info: ArrowCellInfo) {
        let pos = (info.global_x, info.global_y);
        if info.arrow_type == 29 {
            let cell = MusicCell {
                node_idx: info.node_idx,
                extra: info.extra,
                global_x: info.global_x,
                global_y: info.global_y,
            };
            if let Some(existing) = self
                .music_cells
                .iter_mut()
                .find(|m| (m.global_x, m.global_y) == pos)
            {
                *existing = cell;
            } else {
                self.music_cells.push(cell);
            }
        } else if let Some(idx) = self
            .music_cells
            .iter()
            .position(|m| (m.global_x, m.global_y) == pos)
        {
            self.music_cells.swap_remove(idx);
        }
    }

    fn rebuild_back_adj(&mut self) {
        for v in &mut self.adj_back_links {
            v.clear();
        }
        for (u, links) in self.adj_links.iter().enumerate() {
            for &v in links {
                if (v as usize) < self.adj_back_links.len() {
                    self.adj_back_links[v as usize].push(u as u32);
                }
            }
        }
        for (u, dets) in self.adj_detectors.iter().enumerate() {
            for &d in dets {
                if (d as usize) < self.adj_back_links.len() {
                    self.adj_back_links[d as usize].push(u as u32);
                }
            }
        }
    }

    pub fn compile<W: WorldSource>(
        &mut self,
        world: &W,
        state: &mut GraphState,
    ) -> Result<(), UnsupportedArrow> {
        let is_first_build = self.cell_map.is_empty();

        if is_first_build {
            self.scratch.clear();
            let mut unsupported: Option<UnsupportedArrow> = None;

            world.for_each_chunk(|chunk| {
                if unsupported.is_some() {
                    return;
                }

                let (cx, cy) = chunk.coords();
                let chunk_idx = if let Some(&idx) = self.chunk_map.get(&(cx, cy)) {
                    idx
                } else {
                    let idx = self.chunk_count as u32;
                    self.chunk_map.insert((cx, cy), idx);
                    self.chunk_cells.push([CompactCell::default(); 256]);
                    self.chunk_coords.push((cx, cy));
                    self.chunk_count += 1;
                    state.register_chunk(idx, cx, cy);
                    idx
                };

                let cells = &mut self.chunk_cells[chunk_idx as usize];
                for local_idx in 0..256 {
                    let (arrow_type, rotation, flipped, signal, extra) = chunk.get_arrow(local_idx);
                    if arrow_type != 0 {
                        let lx = (local_idx % 16) as i32;
                        let ly = (local_idx / 16) as i32;
                        let gx = cx * 16 + lx;
                        let gy = cy * 16 + ly;

                        if arrow_to_node_type(arrow_type).is_none() {
                            unsupported = Some(UnsupportedArrow {
                                arrow_type,
                                x: gx,
                                y: gy,
                            });
                            return;
                        }

                        cells[local_idx] =
                            CompactCell::from_raw(arrow_type, rotation, flipped, extra);
                        self.scratch.scanned.insert(
                            (gx, gy),
                            (
                                arrow_type, rotation, flipped, signal, extra, chunk_idx, local_idx,
                            ),
                        );
                    }
                }
            });

            if let Some(err) = unsupported {
                state.clear();
                self.clear();
                return Err(err);
            }

            state.ensure_chunk_capacity(self.chunk_count);
            state.ensure_node_capacity(self.scratch.scanned.len());
            self.ensure_adj_capacity(self.scratch.scanned.len());

            let mut node_idx_counter = 0u32;
            for (&(gx, gy), &(arrow_type, rotation, flipped, _, extra, chunk_idx, local_idx)) in
                &self.scratch.scanned
            {
                let node_idx = node_idx_counter;
                node_idx_counter += 1;
                self.cell_map.insert(
                    (gx, gy),
                    ArrowCellInfo {
                        node_idx,
                        arrow_type,
                        rotation,
                        flipped,
                        extra,
                        chunk_idx,
                        local_idx,
                        global_x: gx,
                        global_y: gy,
                    },
                );
                state.chunks[chunk_idx as usize].nodes[local_idx] = node_idx;
            }

            for (&(gx, gy), cell) in &self.cell_map {
                let node_type = arrow_to_node_type(cell.arrow_type).unwrap();
                let is_entry = is_entry_point(node_type);
                let is_add = is_additional_update(node_type);
                let is_requeue = is_requeue_type(node_type);
                let init_signal = node_signal_from_arrow(
                    cell.arrow_type,
                    cell.extra,
                    self.scratch.scanned[&(gx, gy)].3,
                );

                let mut flags = 0u8;
                if is_entry {
                    flags |= FLAG_IS_UPDATED;
                }
                if is_add {
                    flags |= FLAG_IS_ADDITIONAL_UPDATE;
                }
                if is_requeue {
                    flags |= FLAG_IS_REQUEUE_TYPE;
                }

                let node = &mut state.nodes[cell.node_idx as usize];
                node.set_type_id(node_type);
                node.flags = flags;
                node.signal = init_signal;
                node.last_signal = init_signal;
                node.signals_count = 0;
                node.blocked_count = 0;
                node.detectors_count = 0;

                let cold = &mut state.cold_nodes[cell.node_idx as usize];
                *cold = DEFAULT_NODE_COLD;
                cold.chunk_idx = cell.chunk_idx;
                cold.pos_hash = hash_xy(gx, gy);
                cold.is_entry_point = is_entry;

                state.render_signals[cell.node_idx as usize] = 0xff;
            }

            // First pass: resolve blocked_link and detected_link
            for (&(gx, gy), cell) in &self.cell_map {
                let blocked_link = if cell.arrow_type == 3 {
                    let (bx, by) = get_relative_pos(gx, gy, cell.rotation, cell.flipped, 1, 0);
                    self.cell_map
                        .get(&(bx, by))
                        .map(|c| c.node_idx)
                        .unwrap_or(u32::MAX)
                } else {
                    u32::MAX
                };
                state.cold_nodes[cell.node_idx as usize].blocked_link = blocked_link;

                let detected_link = if cell.arrow_type == 5 {
                    let (bx, by) = get_relative_pos(gx, gy, cell.rotation, cell.flipped, -1, 0);
                    self.cell_map.get(&(bx, by)).map(|c| c.node_idx)
                } else {
                    None
                };
                state.detected_links[cell.node_idx as usize] = detected_link;
            }

            // Second pass: resolve links & detectors
            for (&(gx, gy), cell) in &self.cell_map {
                let u_idx = cell.node_idx as usize;
                let mut links = [0u32; 4];
                let mut links_count = 0usize;
                self.adj_links[u_idx].clear();
                self.adj_detectors[u_idx].clear();

                let relations = get_arrow_relations(cell.arrow_type);
                for &(fwd, side) in relations {
                    if links_count >= 4 {
                        break;
                    }
                    let (tx, ty) = get_relative_pos(gx, gy, cell.rotation, cell.flipped, fwd, side);
                    if let Some(target) = self.cell_map.get(&(tx, ty)) {
                        // A detector ignores normal incoming signal links from any non-blocker
                        // arrow; it only activates via `detectors[]` from the cell behind it.
                        let target_is_detector =
                            state.nodes[target.node_idx as usize].type_id() == NODE_TYPE_DETECTOR;
                        if target_is_detector && cell.arrow_type != 3 {
                            continue;
                        }
                        if !links[..links_count].contains(&target.node_idx) {
                            links[links_count] = target.node_idx;
                            links_count += 1;
                            self.adj_links[u_idx].push(target.node_idx);
                        }
                    }
                }
                state.update_node_back_links(cell.node_idx, &links[..links_count]);
                let mut packed = [0u32; 4];
                packed[..links_count].copy_from_slice(&links[..links_count]);
                state.node_links[u_idx] = packed;
                state.nodes[u_idx].links_count = links_count as u8;
            }

            for cell in self.cell_map.values() {
                if cell.arrow_type == 5 {
                    if let Some(target_idx) = state.detected_links[cell.node_idx as usize] {
                        let t_idx = target_idx as usize;
                        let blocked_by_target = state.nodes[t_idx].type_id() == NODE_TYPE_BLOCKER
                            && state.cold_nodes[t_idx].blocked_link == cell.node_idx;
                        if !blocked_by_target {
                            let t_node = &mut state.nodes[t_idx];
                            let t_cold = &mut state.cold_nodes[t_idx];
                            let d_count = t_node.detectors_count as usize;
                            if d_count < 4 && !t_cold.detectors[..d_count].contains(&cell.node_idx)
                            {
                                t_cold.detectors[d_count] = cell.node_idx;
                                t_node.detectors_count += 1;
                                self.adj_detectors[t_idx].push(cell.node_idx);
                            }
                        }
                    }
                }
            }

            for cell in self.cell_map.values() {
                state.full_node_state_calculate(cell.node_idx);
                let n = &state.nodes[cell.node_idx as usize];
                if is_entry_point(n.type_id()) || is_additional_update(n.type_id()) || n.signal > 0
                {
                    state.mark_node_as_changed_non_temp(cell.node_idx);
                }
            }

            self.rebuild_back_adj();
            if self.optimization_enabled && !self.async_optimization {
                self.optimizer.rebuild_all(
                    state,
                    &self.adj_links,
                    &self.adj_back_links,
                    &self.adj_detectors,
                );
            }
            self.blocker_count = state
                .nodes
                .iter()
                .filter(|n| n.type_id() == NODE_TYPE_BLOCKER)
                .count();
            state.has_blockers = self.blocker_count > 0;
            self.rebuild_button_lists();
            self.rebuild_music_list();
            self.last_compile_outcome = CompileOutcome::FullBuild;
        } else {
            // Fast flat per-chunk diff (zero HashMap inserts/lookups for unchanged cells)
            self.seen_chunks.clear();
            self.seen_chunks.resize(self.chunk_count, false);
            self.scratch.removed.clear();
            self.scratch.added_or_modified.clear();
            self.scratch.changed_cells.clear();
            self.scratch.affected_positions.clear();
            self.scratch.nodes_to_recalc.clear();

            let mut unsupported: Option<UnsupportedArrow> = None;

            world.for_each_chunk(|chunk| {
                if unsupported.is_some() {
                    return;
                }
                let (cx, cy) = chunk.coords();
                if let Some(&chunk_idx) = self.chunk_map.get(&(cx, cy)) {
                    let c_u = chunk_idx as usize;
                    self.seen_chunks[c_u] = true;
                    let cells = &self.chunk_cells[c_u];
                    for local_idx in 0..256 {
                        let (arrow_type, rotation, flipped, signal, extra) =
                            chunk.get_arrow(local_idx);
                        let cur = if arrow_type == 0 {
                            CompactCell::default()
                        } else {
                            CompactCell::from_raw(arrow_type, rotation, flipped, extra)
                        };
                        let prev = cells[local_idx];
                        if cur != prev {
                            let lx = (local_idx % 16) as i32;
                            let ly = (local_idx / 16) as i32;
                            let gx = cx * 16 + lx;
                            let gy = cy * 16 + ly;
                            if arrow_type == 0 {
                                self.scratch.removed.push((gx, gy));
                            } else {
                                if arrow_to_node_type(arrow_type).is_none() {
                                    unsupported = Some(UnsupportedArrow {
                                        arrow_type,
                                        x: gx,
                                        y: gy,
                                    });
                                    return;
                                }
                                self.scratch.added_or_modified.push((gx, gy));
                                self.scratch.changed_cells.push((
                                    (gx, gy),
                                    (
                                        arrow_type, rotation, flipped, signal, extra, chunk_idx,
                                        local_idx,
                                    ),
                                ));
                            }
                        }
                    }
                } else {
                    let chunk_idx = self.chunk_count as u32;
                    self.chunk_map.insert((cx, cy), chunk_idx);
                    self.chunk_cells.push([CompactCell::default(); 256]);
                    self.chunk_coords.push((cx, cy));
                    self.seen_chunks.push(true);
                    self.chunk_count += 1;
                    state.register_chunk(chunk_idx, cx, cy);
                    for local_idx in 0..256 {
                        let (arrow_type, rotation, flipped, signal, extra) =
                            chunk.get_arrow(local_idx);
                        if arrow_type != 0 {
                            let lx = (local_idx % 16) as i32;
                            let ly = (local_idx / 16) as i32;
                            let gx = cx * 16 + lx;
                            let gy = cy * 16 + ly;
                            if arrow_to_node_type(arrow_type).is_none() {
                                unsupported = Some(UnsupportedArrow {
                                    arrow_type,
                                    x: gx,
                                    y: gy,
                                });
                                return;
                            }
                            self.scratch.added_or_modified.push((gx, gy));
                            self.scratch.changed_cells.push((
                                (gx, gy),
                                (
                                    arrow_type, rotation, flipped, signal, extra, chunk_idx,
                                    local_idx,
                                ),
                            ));
                        }
                    }
                }
            });

            if let Some(err) = unsupported {
                state.clear();
                self.clear();
                return Err(err);
            }

            // Detect vanished chunks
            for c_u in 0..self.chunk_coords.len() {
                if !self.seen_chunks[c_u] {
                    let (cx, cy) = self.chunk_coords[c_u];
                    let cells = &self.chunk_cells[c_u];
                    for local_idx in 0..256 {
                        if cells[local_idx].arrow_type != 0 {
                            let lx = (local_idx % 16) as i32;
                            let ly = (local_idx / 16) as i32;
                            self.scratch.removed.push((cx * 16 + lx, cy * 16 + ly));
                        }
                    }
                }
            }

            if self.scratch.removed.is_empty() && self.scratch.added_or_modified.is_empty() {
                self.last_compile_outcome = CompileOutcome::Unchanged;
                return Ok(());
            }

            // If most of the previous map was removed (e.g. player switched from a large map
            // to a smaller map inside the same GameScene), perform a clean full rebuild so
            // no stale nodes, chunks, or free-list entries remain.
            if self.scratch.removed.len() > self.cell_map.len() / 2 {
                let opt_enabled = self.optimization_enabled;
                let async_opt = self.async_optimization;
                let saved_seed = state.seed;
                *self = Self::new();
                self.optimization_enabled = opt_enabled;
                self.async_optimization = async_opt;
                *state = GraphState::new();
                state.seed = saved_seed;
                return self.compile(world, state);
            }

            // Collect ±2 affected neighborhood BEFORE mutating
            let added_positions_set: HashSet<(i32, i32)> =
                self.scratch.added_or_modified.iter().copied().collect();
            for &pos in self
                .scratch
                .removed
                .iter()
                .chain(self.scratch.added_or_modified.iter())
            {
                for dx in -2..=2 {
                    for dy in -2..=2 {
                        let npos = (pos.0 + dx, pos.1 + dy);
                        if self.cell_map.contains_key(&npos) || added_positions_set.contains(&npos)
                        {
                            self.scratch.affected_positions.insert(npos);
                        }
                    }
                }
            }

            // Collect nodes to dismantle locally (only paths/cycles touching edited area)
            let mut dismantle_targets: HashSet<u32> = HashSet::new();
            for &pos in &self.scratch.affected_positions {
                if let Some(cell) = self.cell_map.get(&pos) {
                    dismantle_targets.insert(cell.node_idx);
                }
            }
            for &pos in self
                .scratch
                .removed
                .iter()
                .chain(self.scratch.added_or_modified.iter())
            {
                if let Some(cell) = self.cell_map.get(&pos) {
                    let u_idx = cell.node_idx as usize;
                    if u_idx < self.adj_links.len() {
                        for &t in &self.adj_links[u_idx] {
                            dismantle_targets.insert(t);
                        }
                    }
                    if u_idx < self.adj_detectors.len() {
                        for &d in &self.adj_detectors[u_idx] {
                            dismantle_targets.insert(d);
                        }
                    }
                }
            }

            let mut opt_dirty: HashSet<u32> = HashSet::new();
            self.optimizer.dismantle_for_nodes(
                &dismantle_targets,
                state,
                &self.adj_links,
                &self.adj_detectors,
                &mut opt_dirty,
            );

            let mut detector_targets_to_refresh: HashSet<u32> = HashSet::new();

            // 1. Remove deleted arrows
            let removed_list = std::mem::take(&mut self.scratch.removed);
            for pos in &removed_list {
                let pos = *pos;
                let Some(old) = self.cell_map.remove(&pos) else {
                    continue;
                };
                if old.arrow_type == 3 {
                    self.blocker_count = self.blocker_count.saturating_sub(1);
                }
                self.update_button_on_remove(pos, old.arrow_type);
                self.update_music_on_remove(pos, old.arrow_type);
                self.chunk_cells[old.chunk_idx as usize][old.local_idx] = CompactCell::default();

                let node_idx = old.node_idx;
                let u_idx = node_idx as usize;
                state.chunks[old.chunk_idx as usize].nodes[old.local_idx] = u32::MAX;
                let old_cnt = state.nodes[u_idx].links_count as usize;
                let old_links = state.node_links[u_idx];
                for &t in &old_links[..old_cnt] {
                    self.scratch.nodes_to_recalc.insert(t);
                }
                if let Some(old_det) = state.detected_links[u_idx] {
                    detector_targets_to_refresh.insert(old_det);
                }
                state.update_node_back_links(node_idx, &[]);
                state.node_links[u_idx] = [0; 4];
                state.nodes[u_idx].links_count = 0;
                self.set_adj_links(node_idx, &[]);
                self.set_adj_detectors(node_idx, &[]);
                self.adj_back_links[u_idx].clear();

                let n = &mut state.nodes[u_idx];
                n.set_type_id(NODE_TYPE_EMPTY);
                n.signal = NODE_SIGNAL_NONE;
                n.last_signal = NODE_SIGNAL_NONE;
                n.signals_count = 0;
                n.blocked_count = 0;
                n.flags = 0;
                n.detectors_count = 0;
                state.cold_nodes[u_idx] = DEFAULT_NODE_COLD;
                state.detected_links[u_idx] = None;
                state.render_signals[u_idx] = 0xff;
                self.free_node_indices.push(node_idx);
            }
            self.scratch.removed = removed_list;
            self.scratch.removed.clear();

            // 2. Add or update modified arrows
            let changed_len = self.scratch.changed_cells.len();
            for i in 0..changed_len {
                let (pos, item) = self.scratch.changed_cells[i];
                let (node_idx, old_arrow_type) = if let Some(existing) = self.cell_map.get(&pos) {
                    (existing.node_idx, Some(existing.arrow_type))
                } else if let Some(reused) = self.free_node_indices.pop() {
                    (reused, None)
                } else {
                    let new_idx = state.nodes.len() as u32;
                    state.ensure_node_capacity((new_idx + 1) as usize);
                    (new_idx, None)
                };

                if old_arrow_type == Some(3) {
                    self.blocker_count = self.blocker_count.saturating_sub(1);
                }
                if item.0 == 3 {
                    self.blocker_count += 1;
                }

                state.ensure_node_capacity((node_idx + 1) as usize);
                self.ensure_adj_capacity(state.nodes.len());

                let info = ArrowCellInfo {
                    node_idx,
                    arrow_type: item.0,
                    rotation: item.1,
                    flipped: item.2,
                    extra: item.4,
                    chunk_idx: item.5,
                    local_idx: item.6,
                    global_x: pos.0,
                    global_y: pos.1,
                };
                self.cell_map.insert(pos, info);
                self.chunk_cells[item.5 as usize][item.6] =
                    CompactCell::from_raw(item.0, item.1, item.2, item.4);
                state.chunks[item.5 as usize].nodes[item.6] = node_idx;
                self.update_button_on_upsert(info);
                self.update_music_on_upsert(info);

                let node_type = arrow_to_node_type(item.0).unwrap();
                let is_entry = is_entry_point(node_type);
                let is_add = is_additional_update(node_type);
                let is_requeue = is_requeue_type(node_type);
                let init_signal = node_signal_from_arrow(item.0, item.4, item.3);

                let mut flags = 0u8;
                if is_entry {
                    flags |= FLAG_IS_UPDATED;
                }
                if is_add {
                    flags |= FLAG_IS_ADDITIONAL_UPDATE;
                }
                if is_requeue {
                    flags |= FLAG_IS_REQUEUE_TYPE;
                }

                let n_u = node_idx as usize;
                let prev_det = state.detected_links[n_u];
                if let Some(pd) = prev_det {
                    detector_targets_to_refresh.insert(pd);
                }

                let node = &mut state.nodes[n_u];
                node.set_type_id(node_type);
                node.flags = flags;
                node.signal = init_signal;
                node.last_signal = init_signal;
                node.signals_count = 0;
                node.blocked_count = 0;

                let cold = &mut state.cold_nodes[n_u];
                *cold = DEFAULT_NODE_COLD;
                cold.chunk_idx = item.5;
                cold.pos_hash = hash_xy(pos.0, pos.1);
                cold.is_entry_point = is_entry;
                state.render_signals[n_u] = 0xff;

                self.scratch.affected_positions.insert(pos);
                self.scratch.nodes_to_recalc.insert(node_idx);
            }
            self.scratch.added_or_modified.clear();
            self.scratch.changed_cells.clear();

            // 3. Re-resolve blocked_link & detected_link for affected positions first
            for &pos in &self.scratch.affected_positions {
                if let Some(&cell) = self.cell_map.get(&pos) {
                    let blocked_link = if cell.arrow_type == 3 {
                        let (bx, by) =
                            get_relative_pos(pos.0, pos.1, cell.rotation, cell.flipped, 1, 0);
                        self.cell_map
                            .get(&(bx, by))
                            .map(|c| c.node_idx)
                            .unwrap_or(u32::MAX)
                    } else {
                        u32::MAX
                    };
                    if state.cold_nodes[cell.node_idx as usize].blocked_link != blocked_link {
                        state.cold_nodes[cell.node_idx as usize].blocked_link = blocked_link;
                        self.scratch.nodes_to_recalc.insert(cell.node_idx);
                    }

                    let detected_link = if cell.arrow_type == 5 {
                        let (bx, by) =
                            get_relative_pos(pos.0, pos.1, cell.rotation, cell.flipped, -1, 0);
                        self.cell_map.get(&(bx, by)).map(|c| c.node_idx)
                    } else {
                        None
                    };
                    let old_det = state.detected_links[cell.node_idx as usize];
                    if old_det != detected_link {
                        if let Some(od) = old_det {
                            detector_targets_to_refresh.insert(od);
                        }
                        if let Some(nd) = detected_link {
                            detector_targets_to_refresh.insert(nd);
                        }
                        state.detected_links[cell.node_idx as usize] = detected_link;
                        self.scratch.nodes_to_recalc.insert(cell.node_idx);
                    }
                    detector_targets_to_refresh.insert(cell.node_idx);
                }
            }

            // 4. Re-resolve outgoing links for affected positions (incremental adj update)
            let affected_list: Vec<(i32, i32)> =
                self.scratch.affected_positions.iter().copied().collect();
            for pos in affected_list {
                if let Some(&cell) = self.cell_map.get(&pos) {
                    let u_idx = cell.node_idx as usize;
                    let mut links = [0u32; 4];
                    let mut links_count = 0usize;

                    let relations = get_arrow_relations(cell.arrow_type);
                    for &(fwd, side) in relations {
                        if links_count >= 4 {
                            break;
                        }
                        let (tx, ty) =
                            get_relative_pos(pos.0, pos.1, cell.rotation, cell.flipped, fwd, side);
                        if let Some(target) = self.cell_map.get(&(tx, ty)) {
                            let target_is_detector = state.nodes[target.node_idx as usize]
                                .type_id()
                                == NODE_TYPE_DETECTOR;
                            if target_is_detector && cell.arrow_type != 3 {
                                continue;
                            }
                            if !links[..links_count].contains(&target.node_idx) {
                                links[links_count] = target.node_idx;
                                links_count += 1;
                            }
                        }
                    }
                    let old_cnt = state.nodes[u_idx].links_count as usize;
                    let old_links = state.node_links[u_idx];
                    for &t in &old_links[..old_cnt] {
                        self.scratch.nodes_to_recalc.insert(t);
                    }
                    for &t in &links[..links_count] {
                        self.scratch.nodes_to_recalc.insert(t);
                    }
                    state.update_node_back_links(cell.node_idx, &links[..links_count]);
                    self.set_adj_links(cell.node_idx, &links[..links_count]);
                    let mut packed = [0u32; 4];
                    packed[..links_count].copy_from_slice(&links[..links_count]);
                    state.node_links[u_idx] = packed;
                    state.nodes[u_idx].links_count = links_count as u8;
                }
            }

            // 5. Local detector refresh (only 4 orthogonal neighbors of affected targets)
            let mut target_positions: Vec<(u32, i32, i32)> =
                Vec::with_capacity(detector_targets_to_refresh.len());
            for &pos in &self.scratch.affected_positions {
                if let Some(&cell) = self.cell_map.get(&pos) {
                    target_positions.push((cell.node_idx, cell.global_x, cell.global_y));
                }
            }
            for &t_idx in &detector_targets_to_refresh {
                let tu = t_idx as usize;
                if tu >= state.nodes.len() || state.nodes[tu].type_id() == NODE_TYPE_EMPTY {
                    continue;
                }
                // Check if already in affected_positions via node_idx scan? Just collect coords from chunks
                let chunk_idx = state.cold_nodes[tu].chunk_idx;
                if (chunk_idx as usize) < self.chunk_coords.len() {
                    let (cx, cy) = self.chunk_coords[chunk_idx as usize];
                    let chunk_nodes = &state.chunks[chunk_idx as usize].nodes;
                    if let Some(local_idx) = chunk_nodes.iter().position(|&id| id == t_idx) {
                        let gx = cx * 16 + (local_idx % 16) as i32;
                        let gy = cy * 16 + (local_idx / 16) as i32;
                        if !target_positions.iter().any(|&(id, _, _)| id == t_idx) {
                            target_positions.push((t_idx, gx, gy));
                        }
                    }
                }
            }

            const ORTHO: [(i32, i32); 4] = [(1, 0), (-1, 0), (0, 1), (0, -1)];
            for (t_idx, tx, ty) in target_positions {
                let tu = t_idx as usize;
                let mut new_dets = [0u32; 4];
                let mut new_det_cnt = 0usize;
                for &(dx, dy) in &ORTHO {
                    if let Some(&nb) = self.cell_map.get(&(tx + dx, ty + dy)) {
                        if nb.arrow_type == 5
                            && state.detected_links[nb.node_idx as usize] == Some(t_idx)
                        {
                            let blocked_by_target = state.nodes[tu].type_id() == NODE_TYPE_BLOCKER
                                && state.cold_nodes[tu].blocked_link == nb.node_idx;
                            if !blocked_by_target
                                && new_det_cnt < 4
                                && !new_dets[..new_det_cnt].contains(&nb.node_idx)
                            {
                                new_dets[new_det_cnt] = nb.node_idx;
                                new_det_cnt += 1;
                            }
                        }
                    }
                }
                let old_det_cnt = state.nodes[tu].detectors_count as usize;
                let old_dets = state.cold_nodes[tu].detectors;
                let changed = old_det_cnt != new_det_cnt
                    || old_dets[..old_det_cnt] != new_dets[..new_det_cnt];
                if changed {
                    for &d in &old_dets[..old_det_cnt] {
                        self.scratch.nodes_to_recalc.insert(d);
                    }
                    for &d in &new_dets[..new_det_cnt] {
                        self.scratch.nodes_to_recalc.insert(d);
                    }
                    state.cold_nodes[tu].detectors = new_dets;
                    state.nodes[tu].detectors_count = new_det_cnt as u8;
                    self.set_adj_detectors(t_idx, &new_dets[..new_det_cnt]);
                    self.scratch.nodes_to_recalc.insert(t_idx);
                }
            }

            // 6. Recalculate affected nodes
            for &node_idx in &self.scratch.nodes_to_recalc {
                if (node_idx as usize) < state.nodes.len() {
                    state.full_node_state_calculate(node_idx);
                    let n = &state.nodes[node_idx as usize];
                    if is_entry_point(n.type_id())
                        || is_additional_update(n.type_id())
                        || n.signal > 0
                    {
                        state.mark_node_as_changed_non_temp(node_idx);
                    }
                    opt_dirty.insert(node_idx);
                }
            }

            // 7. Local incremental re-optimization (no full-map dismantle or snapshot!)
            if self.optimization_enabled {
                for &pos in &self.scratch.affected_positions {
                    if let Some(&cell) = self.cell_map.get(&pos) {
                        opt_dirty.insert(cell.node_idx);
                    }
                }
                self.optimizer.optimize_local(
                    state,
                    &opt_dirty,
                    &self.adj_links,
                    &self.adj_back_links,
                    &self.adj_detectors,
                );
            }
            state.has_blockers = self.blocker_count > 0;
            self.last_compile_outcome = CompileOutcome::IncrementalEdit;
        }

        Ok(())
    }

    fn rebuild_button_lists(&mut self) {
        self.button_cells.clear();
        self.button_pos_map.clear();
        self.music_cells.clear();
        for cell in self.cell_map.values() {
            if cell.arrow_type == 21 || cell.arrow_type == 24 {
                self.button_cells.push(ButtonCell {
                    node_idx: cell.node_idx,
                    chunk_idx: cell.chunk_idx,
                    local_idx: cell.local_idx,
                    arrow_type: cell.arrow_type,
                    global_x: cell.global_x,
                    global_y: cell.global_y,
                });
                self.button_pos_map
                    .insert((cell.global_x, cell.global_y), cell.node_idx);
            }
        }
    }

    fn rebuild_music_list(&mut self) {
        self.music_cells.clear();
        for cell in self.cell_map.values() {
            if cell.arrow_type == 29 {
                self.music_cells.push(MusicCell {
                    node_idx: cell.node_idx,
                    extra: cell.extra,
                    global_x: cell.global_x,
                    global_y: cell.global_y,
                });
            }
        }
    }

    /// Resynchronizes all node signals from `world` (e.g. after Undo/Redo `restore_snapshot`).
    pub fn resync_signals_from_world<W: WorldSource>(
        &mut self,
        world: &W,
        state: &mut GraphState,
    ) -> Result<(), UnsupportedArrow> {
        self.optimizer
            .dismantle_all(state, &self.adj_links, &self.adj_detectors);

        let mut chunk_coords_to_idx = HashMap::new();
        for (&coord, &idx) in &self.chunk_map {
            chunk_coords_to_idx.insert(coord, idx);
        }

        // Read all current signals from world chunks
        world.for_each_chunk(|chunk| {
            let (cx, cy) = chunk.coords();
            for local_idx in 0..256 {
                let (arrow_type, _, _, signal, extra) = chunk.get_arrow(local_idx);
                if arrow_type == 0 {
                    continue;
                }
                let lx = (local_idx % 16) as i32;
                let ly = (local_idx / 16) as i32;
                let gx = cx * 16 + lx;
                let gy = cy * 16 + ly;
                if let Some(cell) = self.cell_map.get(&(gx, gy)) {
                    let sig = node_signal_from_arrow(arrow_type, extra, signal);
                    let n = &mut state.nodes[cell.node_idx as usize];
                    n.signal = sig;
                    n.last_signal = sig;
                    state.render_signals[cell.node_idx as usize] = sig;
                }
            }
        });

        state.changed_nodes.clear();
        state.temp_changed_nodes.clear();
        state.in_changed_list.fill(0);

        for cell in self.cell_map.values() {
            let n = &mut state.nodes[cell.node_idx as usize];
            n.signals_count = 0;
            n.blocked_count = 0;
            n.flags &= !(FLAG_IS_BLOCKED | FLAG_IS_CHANGED | FLAG_IS_UPDATED);
        }

        for cell in self.cell_map.values() {
            state.full_node_state_calculate(cell.node_idx);
            let n = &state.nodes[cell.node_idx as usize];
            if is_entry_point(n.type_id()) || is_additional_update(n.type_id()) || n.signal > 0 {
                state.mark_node_as_changed_non_temp(cell.node_idx);
            }
        }

        if self.optimization_enabled && !self.async_optimization {
            self.optimizer.rebuild_all(
                state,
                &self.adj_links,
                &self.adj_back_links,
                &self.adj_detectors,
            );
        }
        state.has_blockers = state.nodes.iter().any(|n| n.type_id() == NODE_TYPE_BLOCKER);
        Ok(())
    }
}
