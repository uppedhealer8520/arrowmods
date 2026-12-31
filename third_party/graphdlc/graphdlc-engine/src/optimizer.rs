use crate::consts::*;
use crate::path::{PathInternalNode, PathTarget};
use crate::state::GraphState;
use std::collections::{HashMap, HashSet};

const MIN_PATH_NODES: usize = 3;
const MAX_PATH_DISTANCE: u32 = 1000;

#[derive(Clone, Debug)]
pub struct CycleRecord {
    pub cycle_idx: u32,
    pub length: u32,
    pub ring_nodes: Vec<u32>,
    pub extra_nodes: Vec<u32>,
    pub heads: Vec<u32>,
}

#[derive(Clone, Debug)]
pub struct PathRecord {
    pub path_idx: u32,
    pub source_idx: u32,
    pub internal_nodes: Vec<u32>,
    pub targets: Vec<u32>,
}

#[derive(Clone, Copy, Debug)]
pub struct HeadData {
    pub node: u32,
    pub head_type: u8,
    pub offset: u32,
}

/// Read-only snapshot of graph topology used for asynchronous background
/// cycle and path discovery without touching the live `GraphState`.
#[derive(Clone, Debug)]
pub struct TopologySnapshot {
    pub epoch: u64,
    pub node_types: Vec<u8>,
    pub blocked_links: Vec<u32>,
    pub detected_links: Vec<Option<u32>>,
    pub adj_links: Vec<Vec<u32>>,
    pub adj_back_links: Vec<Vec<u32>>,
    pub adj_detectors: Vec<Vec<u32>>,
}

impl TopologySnapshot {
    pub fn from_state(
        epoch: u64,
        state: &GraphState,
        adj_links: &[Vec<u32>],
        adj_back_links: &[Vec<u32>],
        adj_detectors: &[Vec<u32>],
    ) -> Self {
        let n = state.nodes.len();
        let mut node_types = Vec::with_capacity(n);
        let mut blocked_links = Vec::with_capacity(n);
        for i in 0..n {
            node_types.push(state.nodes[i].type_id());
            blocked_links.push(state.cold_nodes[i].blocked_link);
        }
        Self {
            epoch,
            node_types,
            blocked_links,
            detected_links: state.detected_links[..n].to_vec(),
            adj_links: adj_links[..n.min(adj_links.len())].to_vec(),
            adj_back_links: adj_back_links[..n.min(adj_back_links.len())].to_vec(),
            adj_detectors: adj_detectors[..n.min(adj_detectors.len())].to_vec(),
        }
    }

    #[inline(always)]
    fn node_type(&self, idx: u32) -> u8 {
        self.node_types
            .get(idx as usize)
            .copied()
            .unwrap_or(NODE_TYPE_EMPTY)
    }

    #[inline(always)]
    fn links(&self, idx: u32) -> &[u32] {
        self.adj_links
            .get(idx as usize)
            .map(|v| v.as_slice())
            .unwrap_or(&[])
    }

    #[inline(always)]
    fn back_links(&self, idx: u32) -> &[u32] {
        self.adj_back_links
            .get(idx as usize)
            .map(|v| v.as_slice())
            .unwrap_or(&[])
    }

    #[inline(always)]
    fn detectors(&self, idx: u32) -> &[u32] {
        self.adj_detectors
            .get(idx as usize)
            .map(|v| v.as_slice())
            .unwrap_or(&[])
    }
}

#[derive(Clone, Debug)]
pub struct CycleBuildPlan {
    pub length: u32,
    pub ring_nodes: Vec<u32>,
    pub extra_nodes: Vec<(u32, u32)>,
    pub heads: Vec<HeadData>,
}

#[derive(Clone, Debug)]
pub struct PathBuildPlan {
    pub source_node: u32,
    pub max_delay: u32,
    pub targets: Vec<PathTarget>,
    pub internal_nodes: Vec<PathInternalNode>,
}

/// Pure output of background cycle & path discovery, safe to apply onto the
/// live `GraphState` on the simulation thread while preserving live signals.
#[derive(Clone, Debug)]
pub struct OptimizationPlan {
    pub epoch: u64,
    pub cycles: Vec<CycleBuildPlan>,
    pub paths: Vec<PathBuildPlan>,
}

#[derive(Default)]
pub struct GraphOptimizer {
    pub cycles: Vec<Option<CycleRecord>>,
    pub paths: Vec<Option<PathRecord>>,
    pub free_cycle_ids: Vec<u32>,
    pub free_path_ids: Vec<u32>,
}

impl GraphOptimizer {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn clear(&mut self) {
        self.cycles.clear();
        self.paths.clear();
        self.free_cycle_ids.clear();
        self.free_path_ids.clear();
    }

    #[inline(always)]
    fn alloc_cycle_id(&mut self) -> u32 {
        if let Some(id) = self.free_cycle_ids.pop() {
            id
        } else {
            let id = self.cycles.len() as u32;
            self.cycles.push(None);
            id
        }
    }

    #[inline(always)]
    fn alloc_path_id(&mut self) -> u32 {
        if let Some(id) = self.free_path_ids.pop() {
            id
        } else {
            let id = self.paths.len() as u32;
            self.paths.push(None);
            id
        }
    }

    /// Dismantles all active paths and cycles on `state`, restoring uncompressed
    /// signals, links, and detectors on every node so structural edits or signal
    /// resyncs can proceed cleanly.
    pub fn dismantle_all(
        &mut self,
        state: &mut GraphState,
        adj_links: &[Vec<u32>],
        adj_detectors: &[Vec<u32>],
    ) {
        // 1. Dismantle paths first (they may read from cycle READ heads)
        // Skip per-path time_wheel cancellation and clear the wheel once in O(1).
        for slot in self.paths.iter_mut() {
            if let Some(rec) = slot.take() {
                let s_idx = rec.source_idx as usize;
                let s_links = adj_links.get(s_idx).map(|v| v.as_slice()).unwrap_or(&[]);
                let s_dets = adj_detectors
                    .get(s_idx)
                    .map(|v| v.as_slice())
                    .unwrap_or(&[]);
                state.on_path_dismantle_without_cancel(
                    rec.path_idx,
                    rec.source_idx,
                    &rec.internal_nodes,
                    &rec.targets,
                    s_links,
                    s_dets,
                );
            }
        }
        self.paths.clear();
        self.free_path_ids.clear();
        state.time_wheel.clear();
        state.target_to_paths.clear();
        state.max_path_delay = 0;

        // 2. Dismantle cycles
        for slot in self.cycles.iter_mut() {
            if let Some(rec) = slot.take() {
                Self::dismantle_cycle_record(rec, state, adj_links);
            }
        }
        self.cycles.clear();
        self.free_cycle_ids.clear();

        state.has_cycles = false;
        state.has_complex_cycles = false;
        state.complex_cycles_dirty = false;
        state.has_paths = false;
    }

    fn dismantle_cycle_record(rec: CycleRecord, state: &mut GraphState, adj_links: &[Vec<u32>]) {
        let mut all_body = Vec::with_capacity(rec.ring_nodes.len() + rec.extra_nodes.len());
        all_body.extend_from_slice(&rec.ring_nodes);
        all_body.extend_from_slice(&rec.extra_nodes);

        // Collect WRITE/XOR_WRITE/CLEAR heads before dismantle clears head_type
        let mut write_heads = Vec::new();
        for &h in &rec.heads {
            let h_u = h as usize;
            if h_u < state.cold_nodes.len() {
                let ht = state.cold_nodes[h_u].head_type & CYCLE_HEAD_TYPE_MASK;
                if ht != CYCLE_HEAD_TYPE_NONE && ht != CYCLE_HEAD_TYPE_READ {
                    write_heads.push(h);
                }
            }
        }

        // Restore full uncompressed outgoing links on WRITE/XOR_WRITE/CLEAR heads
        // before calling on_cycle_dismantle so its affected-node recalc sees them.
        let mut restore_affected = Vec::new();
        for &h in &write_heads {
            let h_u = h as usize;
            if h_u < adj_links.len() && h_u < state.node_links.len() {
                let full = &adj_links[h_u];
                let len = full.len().min(4);
                let mut packed = [0u32; 4];
                packed[..len].copy_from_slice(&full[..len]);
                state.update_node_back_links(h, &packed[..len]);
                state.node_links[h_u] = packed;
                state.nodes[h_u].links_count = len as u8;
                for &t in &packed[..len] {
                    restore_affected.push(t);
                }
            }
        }

        state.on_cycle_dismantle(rec.cycle_idx, &all_body, &rec.heads);
        for &h in &rec.heads {
            if (h as usize) < state.cold_nodes.len() {
                state.cold_nodes[h as usize].head_type = CYCLE_HEAD_TYPE_NONE;
                state.cold_nodes[h as usize].is_in_cycle = false;
                state.nodes[h as usize].flags &= !(FLAG_IS_CYCLE_HEAD | FLAG_IS_READ_HEAD);
            }
        }
        for target in restore_affected {
            state.full_node_state_calculate(target);
        }
    }

    pub fn dismantle_path_by_idx(
        &mut self,
        path_idx: u32,
        state: &mut GraphState,
        adj_links: &[Vec<u32>],
        adj_detectors: &[Vec<u32>],
        out_dirty: &mut HashSet<u32>,
    ) {
        let p_u = path_idx as usize;
        if p_u >= self.paths.len() {
            return;
        }
        let Some(rec) = self.paths[p_u].take() else {
            return;
        };
        let s_idx = rec.source_idx as usize;
        let s_links = adj_links.get(s_idx).map(|v| v.as_slice()).unwrap_or(&[]);
        let s_dets = adj_detectors
            .get(s_idx)
            .map(|v| v.as_slice())
            .unwrap_or(&[]);
        state.on_path_dismantle(
            rec.path_idx,
            rec.source_idx,
            &rec.internal_nodes,
            &rec.targets,
            s_links,
            s_dets,
        );
        self.free_path_ids.push(rec.path_idx);
        out_dirty.insert(rec.source_idx);
        for &n in &rec.internal_nodes {
            out_dirty.insert(n);
        }
        for &t in &rec.targets {
            out_dirty.insert(t);
        }
    }

    pub fn dismantle_paths_for_node(
        &mut self,
        node_idx: u32,
        state: &mut GraphState,
        adj_links: &[Vec<u32>],
        adj_detectors: &[Vec<u32>],
        out_dirty: &mut HashSet<u32>,
    ) {
        let n_u = node_idx as usize;
        let mut to_dismantle: Vec<u32> = Vec::new();
        if n_u < state.cold_nodes.len() && state.cold_nodes[n_u].is_in_path {
            let p = state.cold_nodes[n_u].path_idx;
            if p != u32::MAX && !to_dismantle.contains(&p) {
                to_dismantle.push(p);
            }
        }
        if n_u < state.node_paths_count.len() {
            let cnt = state.node_paths_count[n_u] as usize;
            for i in 0..cnt {
                let p = state.node_paths[n_u][i];
                if !to_dismantle.contains(&p) {
                    to_dismantle.push(p);
                }
            }
        }
        if let Some(tpaths) = state.target_to_paths.get(&node_idx) {
            for &p in tpaths {
                if !to_dismantle.contains(&p) {
                    to_dismantle.push(p);
                }
            }
        }
        for p in to_dismantle {
            self.dismantle_path_by_idx(p, state, adj_links, adj_detectors, out_dirty);
        }
    }

    pub fn dismantle_cycle_by_idx(
        &mut self,
        cycle_idx: u32,
        state: &mut GraphState,
        adj_links: &[Vec<u32>],
        adj_detectors: &[Vec<u32>],
        out_dirty: &mut HashSet<u32>,
    ) {
        let c_u = cycle_idx as usize;
        if c_u >= self.cycles.len() {
            return;
        }
        let Some(rec) = self.cycles[c_u].take() else {
            return;
        };

        // First dismantle any paths touching this cycle's heads or body
        for &h in &rec.heads {
            self.dismantle_paths_for_node(h, state, adj_links, adj_detectors, out_dirty);
        }
        for &n in &rec.ring_nodes {
            self.dismantle_paths_for_node(n, state, adj_links, adj_detectors, out_dirty);
        }
        for &n in &rec.extra_nodes {
            self.dismantle_paths_for_node(n, state, adj_links, adj_detectors, out_dirty);
        }

        out_dirty.extend(rec.ring_nodes.iter().copied());
        out_dirty.extend(rec.extra_nodes.iter().copied());
        out_dirty.extend(rec.heads.iter().copied());

        let id = rec.cycle_idx;
        Self::dismantle_cycle_record(rec, state, adj_links);
        self.free_cycle_ids.push(id);
    }

    pub fn dismantle_for_nodes(
        &mut self,
        nodes: &HashSet<u32>,
        state: &mut GraphState,
        adj_links: &[Vec<u32>],
        adj_detectors: &[Vec<u32>],
        out_dirty: &mut HashSet<u32>,
    ) {
        for &u in nodes {
            self.dismantle_paths_for_node(u, state, adj_links, adj_detectors, out_dirty);
        }

        let mut cycles_to_dismantle: Vec<u32> = Vec::new();
        for &u in nodes {
            let u_idx = u as usize;
            if u_idx < state.cold_nodes.len() && state.cold_nodes[u_idx].is_in_cycle {
                let c_idx = state.cold_nodes[u_idx].cycle_idx;
                if !cycles_to_dismantle.contains(&c_idx) {
                    cycles_to_dismantle.push(c_idx);
                }
            }
        }
        for c_idx in cycles_to_dismantle {
            self.dismantle_cycle_by_idx(c_idx, state, adj_links, adj_detectors, out_dirty);
        }

        state.has_cycles = state.cycles.iter().any(|c| c.is_some());
        state.has_paths = state.paths.iter().any(|p| p.is_valid());
        state.complex_cycles_dirty = true;
    }

    fn apply_single_cycle(&mut self, state: &mut GraphState, cplan: CycleBuildPlan) {
        let cycle_idx = self.alloc_cycle_id();
        let cycle_len = cplan.length;

        for (i, &node_idx) in cplan.ring_nodes.iter().enumerate() {
            let offset = (cplan.ring_nodes.len() - i - 1) as u32;
            let cold = &mut state.cold_nodes[node_idx as usize];
            cold.cycle_idx = cycle_idx;
            cold.cycle_offset = offset;
            cold.head_type = CYCLE_HEAD_TYPE_NONE;
            cold.is_in_cycle = true;
            state.nodes[node_idx as usize].flags &= !(FLAG_IS_CYCLE_HEAD | FLAG_IS_READ_HEAD);
        }

        for &(extra_idx, offset) in &cplan.extra_nodes {
            let cold = &mut state.cold_nodes[extra_idx as usize];
            cold.cycle_idx = cycle_idx;
            cold.cycle_offset = offset;
            cold.head_type = CYCLE_HEAD_TYPE_NONE;
            cold.is_in_cycle = true;
            state.nodes[extra_idx as usize].flags &= !(FLAG_IS_CYCLE_HEAD | FLAG_IS_READ_HEAD);
        }

        let mut head_ids = Vec::with_capacity(cplan.heads.len());
        for h in &cplan.heads {
            let cold = &mut state.cold_nodes[h.node as usize];
            cold.cycle_idx = cycle_idx;
            cold.cycle_offset = h.offset;
            cold.head_type = h.head_type;
            cold.is_in_cycle = true;
            if h.head_type == CYCLE_HEAD_TYPE_READ {
                state.nodes[h.node as usize].flags |= FLAG_IS_READ_HEAD;
            } else if h.head_type != CYCLE_HEAD_TYPE_NONE {
                state.nodes[h.node as usize].flags |= FLAG_IS_CYCLE_HEAD;
            }
            head_ids.push(h.node);
        }

        let mut all_body_for_build =
            Vec::with_capacity(cplan.ring_nodes.len() + cplan.extra_nodes.len());
        all_body_for_build.extend_from_slice(&cplan.ring_nodes);
        for &(en, _) in &cplan.extra_nodes {
            all_body_for_build.push(en);
        }

        let body_set: HashSet<u32> = all_body_for_build.iter().copied().collect();
        for h in &cplan.heads {
            if h.head_type != CYCLE_HEAD_TYPE_NONE && h.head_type != CYCLE_HEAD_TYPE_READ {
                let h_u = h.node as usize;
                let orig_cnt = state.nodes[h_u].links_count as usize;
                let orig_links = state.node_links[h_u];
                let mut filtered = [0u32; 4];
                let mut filtered_len = 0usize;
                for &l in &orig_links[..orig_cnt] {
                    if !body_set.contains(&l) {
                        filtered[filtered_len] = l;
                        filtered_len += 1;
                    }
                }
                state.update_node_back_links(h.node, &filtered[..filtered_len]);
                state.node_links[h_u] = filtered;
                state.nodes[h_u].links_count = filtered_len as u8;
            }
        }

        state.on_cycle_build(cycle_idx, cycle_len, &all_body_for_build, &head_ids);
        for h in &cplan.heads {
            state.mark_node_as_changed_non_temp(h.node);
        }

        let extra_ids: Vec<u32> = cplan.extra_nodes.iter().map(|&(id, _)| id).collect();
        self.cycles[cycle_idx as usize] = Some(CycleRecord {
            cycle_idx,
            length: cycle_len,
            ring_nodes: cplan.ring_nodes,
            extra_nodes: extra_ids,
            heads: head_ids,
        });
    }

    fn apply_single_path(&mut self, state: &mut GraphState, pplan: PathBuildPlan) {
        let path_idx = self.alloc_path_id();
        state.on_path_build(
            path_idx,
            pplan.source_node,
            pplan.max_delay,
            &pplan.targets,
            &pplan.internal_nodes,
        );
        let built =
            (path_idx as usize) < state.paths.len() && state.paths[path_idx as usize].is_valid();
        if built {
            let int_ids: Vec<u32> = pplan.internal_nodes.iter().map(|p| p.node_idx).collect();
            let tgt_ids: Vec<u32> = pplan.targets.iter().map(|t| t.target_node).collect();
            self.paths[path_idx as usize] = Some(PathRecord {
                path_idx,
                source_idx: pplan.source_node,
                internal_nodes: int_ids,
                targets: tgt_ids,
            });
        } else {
            self.free_path_ids.push(path_idx);
        }
    }

    /// Runs strictly local cycle and path discovery around `dirty_nodes` directly
    /// on live `state` without cloning a full-map `TopologySnapshot`.
    pub fn optimize_local(
        &mut self,
        state: &mut GraphState,
        dirty_nodes: &HashSet<u32>,
        adj_links: &[Vec<u32>],
        adj_back_links: &[Vec<u32>],
        adj_detectors: &[Vec<u32>],
    ) {
        let n = state.nodes.len();
        if n == 0 || dirty_nodes.is_empty() {
            return;
        }

        // Expand seed set to dirty nodes + 1-hop neighbors
        let mut seeds: HashSet<u32> = HashSet::with_capacity(dirty_nodes.len() * 2);
        for &u in dirty_nodes {
            let u_idx = u as usize;
            if u_idx >= n || state.nodes[u_idx].type_id() == NODE_TYPE_EMPTY {
                continue;
            }
            seeds.insert(u);
            if u_idx < adj_links.len() {
                for &v in &adj_links[u_idx] {
                    if (v as usize) < n && state.nodes[v as usize].type_id() != NODE_TYPE_EMPTY {
                        seeds.insert(v);
                    }
                }
            }
            if u_idx < adj_back_links.len() {
                for &v in &adj_back_links[u_idx] {
                    if (v as usize) < n && state.nodes[v as usize].type_id() != NODE_TYPE_EMPTY {
                        seeds.insert(v);
                    }
                }
            }
        }

        if seeds.is_empty() {
            return;
        }

        // 1. Local cycle discovery (only traverses uncompressed can_be_in_cycle nodes)
        let mut index_of: HashMap<u32, u32> = HashMap::new();
        let mut low_of: HashMap<u32, u32> = HashMap::new();
        let mut on_stack: HashSet<u32> = HashSet::new();
        let mut scc_stack: Vec<u32> = Vec::new();
        let mut call_stack: Vec<(u32, usize)> = Vec::new();
        let mut counter = 0u32;
        let mut candidate_rings: Vec<Vec<u32>> = Vec::new();

        let is_eligible_cycle_node = |node: u32, st: &GraphState| -> bool {
            let idx = node as usize;
            idx < st.nodes.len()
                && !st.cold_nodes[idx].is_in_cycle
                && !st.cold_nodes[idx].is_in_path
                && Self::can_be_in_cycle(st.nodes[idx].type_id())
        };

        for &root in &seeds {
            if index_of.contains_key(&root) || !is_eligible_cycle_node(root, state) {
                continue;
            }
            let r_u = root as usize;
            let has_out = r_u < adj_links.len()
                && adj_links[r_u]
                    .iter()
                    .any(|&w| is_eligible_cycle_node(w, state));
            if !has_out {
                continue;
            }
            let has_in = r_u < adj_back_links.len()
                && adj_back_links[r_u]
                    .iter()
                    .any(|&p| is_eligible_cycle_node(p, state));
            if !has_in {
                continue;
            }

            index_of.insert(root, counter);
            low_of.insert(root, counter);
            counter += 1;
            scc_stack.push(root);
            on_stack.insert(root);
            call_stack.push((root, 0));

            while let Some((v, edge_idx)) = call_stack.last_mut() {
                let v_val = *v;
                let v_u = v_val as usize;
                let links = adj_links.get(v_u).map(|x| x.as_slice()).unwrap_or(&[]);
                if *edge_idx < links.len() {
                    let w = links[*edge_idx];
                    *edge_idx += 1;
                    if !index_of.contains_key(&w) {
                        if is_eligible_cycle_node(w, state) {
                            index_of.insert(w, counter);
                            low_of.insert(w, counter);
                            counter += 1;
                            scc_stack.push(w);
                            on_stack.insert(w);
                            call_stack.push((w, 0));
                        }
                    } else if on_stack.contains(&w) {
                        let idx_w = index_of[&w];
                        if let Some(lv) = low_of.get_mut(&v_val) {
                            if idx_w < *lv {
                                *lv = idx_w;
                            }
                        }
                    }
                    continue;
                }

                let (finished_v, _) = call_stack.pop().unwrap();
                let low_v = low_of[&finished_v];
                if low_v == index_of[&finished_v] {
                    let mut component = Vec::new();
                    loop {
                        let node = scc_stack.pop().unwrap();
                        on_stack.remove(&node);
                        component.push(node);
                        if node == finished_v {
                            break;
                        }
                    }
                    if component.len() >= 4 {
                        if let Some(ring) = Self::extract_simple_ring(&component, adj_links) {
                            candidate_rings.push(ring);
                        }
                    }
                }
                if let Some(&(parent, _)) = call_stack.last() {
                    if let Some(lp) = low_of.get_mut(&parent) {
                        if low_v < *lp {
                            *lp = low_v;
                        }
                    }
                }
            }
        }

        if !candidate_rings.is_empty() {
            let mut cycle_set = HashSet::new();
            let mut extra_dirty = HashSet::new();
            for ring in candidate_rings {
                if ring.iter().any(|&id| {
                    let i = id as usize;
                    state.cold_nodes[i].is_in_cycle || state.cold_nodes[i].is_in_path
                }) {
                    continue;
                }
                if let Some((heads, extra_nodes)) = Self::validate_and_extract_io_live(
                    &ring,
                    state,
                    adj_links,
                    adj_back_links,
                    adj_detectors,
                    &mut cycle_set,
                ) {
                    // Dismantle any existing paths touching this new cycle's heads or extra_nodes
                    for h in &heads {
                        self.dismantle_paths_for_node(
                            h.node,
                            state,
                            adj_links,
                            adj_detectors,
                            &mut extra_dirty,
                        );
                    }
                    for &(en, _) in &extra_nodes {
                        self.dismantle_paths_for_node(
                            en,
                            state,
                            adj_links,
                            adj_detectors,
                            &mut extra_dirty,
                        );
                    }
                    let length = ring.len() as u32;
                    self.apply_single_cycle(
                        state,
                        CycleBuildPlan {
                            length,
                            ring_nodes: ring,
                            extra_nodes,
                            heads,
                        },
                    );
                }
            }
            seeds.extend(extra_dirty);
        }

        // 2. Local path discovery over `seeds` (strictly O(visited))
        let mut processed: HashSet<u32> = HashSet::new();
        let mut queue: Vec<u32> = Vec::new();
        let mut internal_nodes: Vec<PathInternalNode> = Vec::new();
        let mut targets: Vec<PathTarget> = Vec::new();
        let mut visited: HashMap<u32, u32> = HashMap::new();
        let mut back_visited: HashSet<u32> = HashSet::new();

        for &start_node in &seeds {
            if processed.contains(&start_node) {
                continue;
            }
            if !Self::is_path_candidate_live(start_node, state, adj_back_links) {
                continue;
            }

            // Walk backward to the earliest candidate
            let mut curr = start_node;
            back_visited.clear();
            let mut walked_cycle = false;
            loop {
                if !back_visited.insert(curr) {
                    walked_cycle = true;
                    break;
                }
                processed.insert(curr);
                if let Some(input) = Self::get_path_input_node_live(curr, state, adj_back_links) {
                    if Self::is_path_candidate_live(input, state, adj_back_links) {
                        curr = input;
                        continue;
                    }
                }
                break;
            }
            if walked_cycle {
                continue;
            }

            let Some(source_node) = Self::get_path_input_node_live(curr, state, adj_back_links)
            else {
                continue;
            };
            let s_idx = source_node as usize;
            let st = state.nodes[s_idx].type_id();
            if st == NODE_TYPE_EMPTY
                || (state.cold_nodes[s_idx].is_in_cycle
                    && (state.cold_nodes[s_idx].head_type & CYCLE_HEAD_TYPE_MASK)
                        != CYCLE_HEAD_TYPE_READ)
            {
                continue;
            }
            if state.cold_nodes[curr as usize].is_in_path {
                continue;
            }
            if state.node_paths_count[s_idx] >= 8 {
                continue;
            }

            // Forward BFS from `curr`
            queue.clear();
            internal_nodes.clear();
            targets.clear();
            visited.clear();

            queue.push(curr);
            visited.insert(curr, 1);
            processed.insert(curr);

            let mut head = 0usize;
            let mut has_cycle = false;
            let mut max_delay = 1u32;

            while head < queue.len() {
                let node_idx = queue[head];
                head += 1;
                let dist = visited[&node_idx];
                if dist > max_delay {
                    max_delay = dist;
                }
                internal_nodes.push(PathInternalNode { node_idx, dist });

                let n_u = node_idx as usize;
                let next_iter = adj_links
                    .get(n_u)
                    .map(|v| v.as_slice())
                    .unwrap_or(&[])
                    .iter()
                    .copied()
                    .chain(
                        adj_detectors
                            .get(n_u)
                            .map(|v| v.as_slice())
                            .unwrap_or(&[])
                            .iter()
                            .copied(),
                    );

                for next in next_iter {
                    let nt = state.nodes[next as usize].type_id();
                    if nt == NODE_TYPE_EMPTY {
                        continue;
                    }
                    if nt == NODE_TYPE_DETECTOR
                        && Self::get_path_input_node_live(next, state, adj_back_links)
                            != Some(node_idx)
                    {
                        continue;
                    }
                    if dist < MAX_PATH_DISTANCE
                        && Self::is_path_candidate_live(next, state, adj_back_links)
                        && Self::get_path_input_node_live(next, state, adj_back_links)
                            == Some(node_idx)
                    {
                        if visited.contains_key(&next) || next == source_node {
                            has_cycle = true;
                            break;
                        }
                        visited.insert(next, dist + 1);
                        processed.insert(next);
                        queue.push(next);
                    } else {
                        if next == source_node || visited.contains_key(&next) {
                            has_cycle = true;
                            break;
                        }
                        targets.push(PathTarget {
                            target_node: next,
                            delay: dist,
                        });
                    }
                }
                if has_cycle {
                    break;
                }
            }

            if has_cycle || internal_nodes.len() < MIN_PATH_NODES {
                continue;
            }

            self.apply_single_path(
                state,
                PathBuildPlan {
                    source_node,
                    max_delay,
                    targets: targets.clone(),
                    internal_nodes: internal_nodes.clone(),
                },
            );
        }

        state.has_cycles = state.cycles.iter().any(|c| c.is_some());
        state.complex_cycles_dirty = true;
        state.recompute_has_complex_cycles();
        state.has_paths = state.paths.iter().any(|p| p.is_valid());
    }

    fn find_read_head_live(
        start: u32,
        cycle_set: &HashSet<u32>,
        state: &GraphState,
        adj_links: &[Vec<u32>],
        adj_back_links: &[Vec<u32>],
    ) -> Option<(u32, Vec<u32>, usize)> {
        let mut current = start;
        let mut distance = 0usize;
        let mut extra_path = Vec::new();
        let mut visited = HashSet::new();

        loop {
            let c_u = current as usize;
            let t = state.nodes[c_u].type_id();
            if t != NODE_TYPE_PATH && t != NODE_TYPE_DETECTOR {
                break;
            }
            if state.cold_nodes[c_u].is_in_cycle {
                return None;
            }
            let links = adj_links.get(c_u).map(|v| v.as_slice()).unwrap_or(&[]);
            if links.len() != 1 {
                return None;
            }
            if t == NODE_TYPE_PATH {
                let back = adj_back_links.get(c_u).map(|v| v.as_slice()).unwrap_or(&[]);
                if back.len() != 1 {
                    return None;
                }
            }
            let next = links[0];
            if cycle_set.contains(&next) {
                return None;
            }
            if !visited.insert(current) {
                return None;
            }
            extra_path.push(current);
            current = next;
            distance += 1;
        }

        if state.nodes[current as usize].type_id() != NODE_TYPE_LOGIC_AND {
            return None;
        }
        if state.cold_nodes[current as usize].is_in_cycle {
            return None;
        }

        Some((current, extra_path, distance))
    }

    fn validate_and_extract_io_live(
        ring: &[u32],
        state: &GraphState,
        adj_links: &[Vec<u32>],
        adj_back_links: &[Vec<u32>],
        adj_detectors: &[Vec<u32>],
        cycle_set: &mut HashSet<u32>,
    ) -> Option<(Vec<HeadData>, Vec<(u32, u32)>)> {
        cycle_set.clear();
        for &n in ring {
            cycle_set.insert(n);
        }

        let path_len = ring.len();
        let mut heads = Vec::new();
        let mut extra_nodes = Vec::new();
        let mut used_heads = HashSet::new();

        for (i, &cycle_node) in ring.iter().enumerate() {
            let rev_idx = path_len - i - 1;
            let mut has_cycle_link = false;
            let cn_u = cycle_node as usize;
            let out_links = adj_links.get(cn_u).map(|v| v.as_slice()).unwrap_or(&[]);
            let out_dets = adj_detectors.get(cn_u).map(|v| v.as_slice()).unwrap_or(&[]);

            for &neighbor in out_links.iter().chain(out_dets.iter()) {
                if !cycle_set.contains(&neighbor) {
                    if state.nodes[neighbor as usize].type_id() == NODE_TYPE_EMPTY {
                        continue;
                    }
                    let (read_node, extra_path, distance) = Self::find_read_head_live(
                        neighbor,
                        cycle_set,
                        state,
                        adj_links,
                        adj_back_links,
                    )?;

                    if distance > 0 {
                        let steps_to_check = 1 + distance;
                        for step in 1..=steps_to_check {
                            let check_node = ring[(i + step) % path_len];
                            let back = adj_back_links
                                .get(check_node as usize)
                                .map(|v| v.as_slice())
                                .unwrap_or(&[]);
                            for &b in back {
                                if !cycle_set.contains(&b) {
                                    return None;
                                }
                            }
                        }
                    }

                    if !used_heads.insert(read_node) {
                        return None;
                    }

                    let offset = ((rev_idx as isize - distance as isize)
                        .rem_euclid(path_len as isize)) as u32;
                    let plen = extra_path.len();
                    for (j, &en) in extra_path.iter().enumerate() {
                        let raw_off = offset as usize + plen - j - 1;
                        let norm_off = (raw_off % path_len) as u32;
                        extra_nodes.push((en, norm_off));
                    }

                    heads.push(HeadData {
                        node: read_node,
                        head_type: CYCLE_HEAD_TYPE_READ,
                        offset,
                    });
                } else {
                    if has_cycle_link {
                        return None;
                    }
                    has_cycle_link = true;
                }
            }

            let mut has_write_link = false;
            let mut has_clear_link = false;
            let back_links = adj_back_links
                .get(cn_u)
                .map(|v| v.as_slice())
                .unwrap_or(&[]);
            for &neighbor in back_links {
                if !cycle_set.contains(&neighbor) {
                    let nb_u = neighbor as usize;
                    if state.cold_nodes[nb_u].is_in_cycle {
                        return None;
                    }
                    let neighbor_links = adj_links.get(nb_u).map(|v| v.as_slice()).unwrap_or(&[]);
                    if neighbor_links.len() != 1 {
                        let mut cycle_links_count = 0usize;
                        for &target in neighbor_links {
                            if cycle_set.contains(&target) {
                                cycle_links_count += 1;
                                if cycle_links_count > 1 {
                                    return None;
                                }
                            } else if state.cold_nodes[target as usize].is_in_cycle
                                && (state.cold_nodes[target as usize].head_type
                                    & CYCLE_HEAD_TYPE_MASK)
                                    == CYCLE_HEAD_TYPE_NONE
                            {
                                return None;
                            }
                        }
                    }
                    let t = state.nodes[nb_u].type_id();
                    if Self::is_entry_point(t)
                        || t == NODE_TYPE_RANDOM
                        || t == NODE_TYPE_DELAY
                        || t == NODE_TYPE_LATCH
                        || t == NODE_TYPE_FLIP_FLOP
                    {
                        return None;
                    }
                    let is_clear =
                        t == NODE_TYPE_BLOCKER && state.cold_nodes[nb_u].blocked_link == cycle_node;
                    if is_clear {
                        if has_clear_link {
                            return None;
                        }
                        has_clear_link = true;
                    } else {
                        if has_write_link {
                            return None;
                        }
                        has_write_link = true;
                    }
                    if !used_heads.insert(neighbor) {
                        return None;
                    }
                    let offset = ((rev_idx + 1) % path_len) as u32;
                    let head_type = if is_clear {
                        CYCLE_HEAD_TYPE_CLEAR
                    } else if state.nodes[cn_u].type_id() == NODE_TYPE_LOGIC_XOR {
                        CYCLE_HEAD_TYPE_XOR_WRITE
                    } else {
                        CYCLE_HEAD_TYPE_WRITE
                    };
                    heads.push(HeadData {
                        node: neighbor,
                        head_type,
                        offset,
                    });
                }
            }
        }

        Some((heads, extra_nodes))
    }

    #[inline(always)]
    fn get_path_input_node_live(
        node_idx: u32,
        state: &GraphState,
        adj_back_links: &[Vec<u32>],
    ) -> Option<u32> {
        let idx = node_idx as usize;
        if state.nodes[idx].type_id() == NODE_TYPE_DETECTOR {
            state.detected_links[idx]
        } else {
            let back = adj_back_links.get(idx).map(|v| v.as_slice()).unwrap_or(&[]);
            if back.len() == 1 {
                Some(back[0])
            } else {
                None
            }
        }
    }

    #[inline(always)]
    fn is_path_candidate_live(
        node_idx: u32,
        state: &GraphState,
        adj_back_links: &[Vec<u32>],
    ) -> bool {
        let idx = node_idx as usize;
        if idx >= state.nodes.len() {
            return false;
        }
        let cold = &state.cold_nodes[idx];
        if cold.is_in_path || cold.is_in_cycle || state.node_paths_count[idx] > 0 {
            return false;
        }
        let t = state.nodes[idx].type_id();
        if t != NODE_TYPE_PATH && t != NODE_TYPE_DETECTOR {
            return false;
        }
        let Some(b) = Self::get_path_input_node_live(node_idx, state, adj_back_links) else {
            return false;
        };
        let b_idx = b as usize;
        let bt = state.nodes[b_idx].type_id();
        let b_cold = &state.cold_nodes[b_idx];
        if bt == NODE_TYPE_EMPTY
            || b_cold.is_in_path
            || (b_cold.is_in_cycle
                && (b_cold.head_type & CYCLE_HEAD_TYPE_MASK) != CYCLE_HEAD_TYPE_READ)
        {
            return false;
        }
        if let Some(back_links) = adj_back_links.get(idx) {
            for &back in back_links {
                let bu = back as usize;
                if state.nodes[bu].type_id() == NODE_TYPE_BLOCKER
                    && state.cold_nodes[bu].blocked_link == node_idx
                {
                    return false;
                }
            }
        }
        true
    }

    /// Runs synchronous Cycle and Path discovery + compression on `state`.
    pub fn rebuild_all(
        &mut self,
        state: &mut GraphState,
        adj_links: &[Vec<u32>],
        adj_back_links: &[Vec<u32>],
        adj_detectors: &[Vec<u32>],
    ) {
        let snapshot =
            TopologySnapshot::from_state(0, state, adj_links, adj_back_links, adj_detectors);
        let plan = Self::discover_all(&snapshot);
        self.apply_plan(state, plan);
    }

    /// Pure, thread-safe discovery of cycles and paths from a read-only `TopologySnapshot`.
    pub fn discover_all(snapshot: &TopologySnapshot) -> OptimizationPlan {
        let n = snapshot.node_types.len();
        let mut is_in_cycle = vec![false; n];
        let mut head_types = vec![CYCLE_HEAD_TYPE_NONE; n];

        let cycles = Self::discover_cycles(snapshot, &mut is_in_cycle, &mut head_types);
        let paths = Self::discover_paths(snapshot, &is_in_cycle, &head_types);

        OptimizationPlan {
            epoch: snapshot.epoch,
            cycles,
            paths,
        }
    }

    /// Applies a previously discovered `OptimizationPlan` onto the live `GraphState`,
    /// preserving all current node signals and in-flight pulses.
    pub fn apply_plan(&mut self, state: &mut GraphState, plan: OptimizationPlan) {
        for cplan in plan.cycles {
            self.apply_single_cycle(state, cplan);
        }

        for pplan in plan.paths {
            self.apply_single_path(state, pplan);
        }

        state.has_cycles = state.cycles.iter().any(|c| c.is_some());
        state.complex_cycles_dirty = true;
        state.recompute_has_complex_cycles();
        state.has_paths = state.paths.iter().any(|p| p.is_valid());
        state.has_blockers = state.nodes.iter().any(|n| n.type_id() == NODE_TYPE_BLOCKER);
    }

    #[inline(always)]
    fn can_be_in_cycle(node_type: u8) -> bool {
        node_type == NODE_TYPE_PATH || node_type == NODE_TYPE_LOGIC_XOR
    }

    #[inline(always)]
    fn is_entry_point(node_type: u8) -> bool {
        node_type == NODE_TYPE_SOURCE
            || node_type == NODE_TYPE_IMPULSE
            || node_type == NODE_TYPE_LOGIC_NOT
            || node_type == NODE_TYPE_BUTTON
            || node_type == NODE_TYPE_DIRECTIONAL_BUTTON
    }

    fn discover_cycles(
        snapshot: &TopologySnapshot,
        is_in_cycle: &mut [bool],
        head_types: &mut [u8],
    ) -> Vec<CycleBuildPlan> {
        let n = snapshot.node_types.len();
        if n < 2 {
            return Vec::new();
        }

        // Iterative Tarjan SCC over eligible nodes
        let mut index_of = vec![u32::MAX; n];
        let mut low_of = vec![u32::MAX; n];
        let mut on_stack = vec![false; n];
        let mut scc_stack: Vec<u32> = Vec::new();
        let mut call_stack: Vec<(u32, usize)> = Vec::new();
        let mut counter = 0u32;
        let mut candidate_rings: Vec<Vec<u32>> = Vec::new();

        for root in 0..n {
            if index_of[root] != u32::MAX {
                continue;
            }
            let rt = snapshot.node_type(root as u32);
            if !Self::can_be_in_cycle(rt) {
                continue;
            }
            if !snapshot
                .links(root as u32)
                .iter()
                .any(|&w| Self::can_be_in_cycle(snapshot.node_type(w)))
            {
                continue;
            }
            if !snapshot
                .back_links(root as u32)
                .iter()
                .any(|&p| Self::can_be_in_cycle(snapshot.node_type(p)))
            {
                continue;
            }

            index_of[root] = counter;
            low_of[root] = counter;
            counter += 1;
            scc_stack.push(root as u32);
            on_stack[root] = true;
            call_stack.push((root as u32, 0));

            while let Some((v, edge_idx)) = call_stack.last_mut() {
                let v_u = *v as usize;
                let links = snapshot.links(*v);
                if *edge_idx < links.len() {
                    let w = links[*edge_idx];
                    *edge_idx += 1;
                    let w_u = w as usize;
                    if index_of[w_u] == u32::MAX {
                        if Self::can_be_in_cycle(snapshot.node_type(w)) {
                            index_of[w_u] = counter;
                            low_of[w_u] = counter;
                            counter += 1;
                            scc_stack.push(w);
                            on_stack[w_u] = true;
                            call_stack.push((w, 0));
                        }
                    } else if on_stack[w_u] && index_of[w_u] < low_of[v_u] {
                        low_of[v_u] = index_of[w_u];
                    }
                    continue;
                }

                let (finished_v, _) = call_stack.pop().unwrap();
                let fv_u = finished_v as usize;
                let low_v = low_of[fv_u];
                if low_v == index_of[fv_u] {
                    let mut component = Vec::new();
                    loop {
                        let node = scc_stack.pop().unwrap();
                        on_stack[node as usize] = false;
                        component.push(node);
                        if node == finished_v {
                            break;
                        }
                    }
                    if component.len() >= 4 {
                        if let Some(ring) =
                            Self::extract_simple_ring(&component, &snapshot.adj_links)
                        {
                            candidate_rings.push(ring);
                        }
                    }
                }
                if let Some(&(parent, _)) = call_stack.last() {
                    let p_u = parent as usize;
                    if low_v < low_of[p_u] {
                        low_of[p_u] = low_v;
                    }
                }
            }
        }

        // Validate I/O and prevent any node overlap across cycles
        let mut claimed = vec![false; n];
        let mut cycle_set = HashSet::new();
        let mut plans = Vec::new();

        for ring in candidate_rings {
            if ring.iter().any(|&id| claimed[id as usize]) {
                continue;
            }
            if let Some((heads, extra_nodes)) = Self::validate_and_extract_io(
                &ring,
                snapshot,
                &mut cycle_set,
                is_in_cycle,
                head_types,
            ) {
                let overlap = heads.iter().any(|h| claimed[h.node as usize])
                    || extra_nodes.iter().any(|&(en, _)| claimed[en as usize]);
                if overlap {
                    continue;
                }

                for &id in &ring {
                    claimed[id as usize] = true;
                    is_in_cycle[id as usize] = true;
                }
                for &(en, _) in &extra_nodes {
                    claimed[en as usize] = true;
                    is_in_cycle[en as usize] = true;
                }
                for h in &heads {
                    claimed[h.node as usize] = true;
                    is_in_cycle[h.node as usize] = true;
                    head_types[h.node as usize] = h.head_type;
                }

                let length = ring.len() as u32;
                plans.push(CycleBuildPlan {
                    length,
                    ring_nodes: ring,
                    extra_nodes,
                    heads,
                });
            }
        }

        plans
    }

    fn extract_simple_ring(component: &[u32], adj_links: &[Vec<u32>]) -> Option<Vec<u32>> {
        let set: HashSet<u32> = component.iter().copied().collect();
        let mut start = component[0];
        for &node in component {
            let inner = adj_links[node as usize]
                .iter()
                .filter(|&&l| set.contains(&l))
                .count();
            if inner != 1 {
                return None;
            }
            if node < start {
                start = node;
            }
        }

        let mut ring = Vec::with_capacity(component.len());
        let mut current = start;
        loop {
            ring.push(current);
            let next = adj_links[current as usize]
                .iter()
                .copied()
                .find(|&l| set.contains(&l))?;
            current = next;
            if current == start || ring.len() > component.len() {
                break;
            }
        }

        if current == start && ring.len() == component.len() {
            Some(ring)
        } else {
            None
        }
    }

    fn find_read_head(
        start: u32,
        cycle_set: &HashSet<u32>,
        snapshot: &TopologySnapshot,
    ) -> Option<(u32, Vec<u32>, usize)> {
        let mut current = start;
        let mut distance = 0usize;
        let mut extra_path = Vec::new();
        let mut visited = HashSet::new();

        loop {
            let t = snapshot.node_type(current);
            if t != NODE_TYPE_PATH && t != NODE_TYPE_DETECTOR {
                break;
            }
            if snapshot.links(current).len() != 1 {
                return None;
            }
            if t == NODE_TYPE_PATH && snapshot.back_links(current).len() != 1 {
                return None;
            }
            let next = snapshot.links(current)[0];
            if cycle_set.contains(&next) {
                return None;
            }
            if !visited.insert(current) {
                return None;
            }
            extra_path.push(current);
            current = next;
            distance += 1;
        }

        if snapshot.node_type(current) != NODE_TYPE_LOGIC_AND {
            return None;
        }

        Some((current, extra_path, distance))
    }

    fn validate_and_extract_io(
        ring: &[u32],
        snapshot: &TopologySnapshot,
        cycle_set: &mut HashSet<u32>,
        is_in_cycle: &[bool],
        head_types: &[u8],
    ) -> Option<(Vec<HeadData>, Vec<(u32, u32)>)> {
        cycle_set.clear();
        for &n in ring {
            cycle_set.insert(n);
        }

        let path_len = ring.len();
        let mut heads = Vec::new();
        let mut extra_nodes = Vec::new();
        let mut used_heads = HashSet::new();

        for (i, &cycle_node) in ring.iter().enumerate() {
            let rev_idx = path_len - i - 1;
            let mut has_cycle_link = false;

            for &neighbor in snapshot
                .links(cycle_node)
                .iter()
                .chain(snapshot.detectors(cycle_node).iter())
            {
                if !cycle_set.contains(&neighbor) {
                    if snapshot.node_type(neighbor) == NODE_TYPE_EMPTY {
                        continue;
                    }
                    let (read_node, extra_path, distance) =
                        Self::find_read_head(neighbor, cycle_set, snapshot)?;

                    if distance > 0 {
                        let steps_to_check = 1 + distance;
                        for step in 1..=steps_to_check {
                            let check_node = ring[(i + step) % path_len];
                            for &b in snapshot.back_links(check_node) {
                                if !cycle_set.contains(&b) {
                                    return None;
                                }
                            }
                        }
                    }

                    if !used_heads.insert(read_node) {
                        return None;
                    }

                    let offset = ((rev_idx as isize - distance as isize)
                        .rem_euclid(path_len as isize)) as u32;
                    let plen = extra_path.len();
                    for (j, &en) in extra_path.iter().enumerate() {
                        let raw_off = offset as usize + plen - j - 1;
                        let norm_off = (raw_off % path_len) as u32;
                        extra_nodes.push((en, norm_off));
                    }

                    heads.push(HeadData {
                        node: read_node,
                        head_type: CYCLE_HEAD_TYPE_READ,
                        offset,
                    });
                } else {
                    if has_cycle_link {
                        return None;
                    }
                    has_cycle_link = true;
                }
            }

            let mut has_write_link = false;
            let mut has_clear_link = false;
            for &neighbor in snapshot.back_links(cycle_node) {
                if !cycle_set.contains(&neighbor) {
                    let neighbor_links = snapshot.links(neighbor);
                    if neighbor_links.len() != 1 {
                        let mut cycle_links_count = 0usize;
                        for &target in neighbor_links {
                            if cycle_set.contains(&target) {
                                cycle_links_count += 1;
                                if cycle_links_count > 1 {
                                    return None;
                                }
                            } else if is_in_cycle[target as usize]
                                && head_types[target as usize] == CYCLE_HEAD_TYPE_NONE
                            {
                                return None;
                            }
                        }
                    }
                    let t = snapshot.node_type(neighbor);
                    if Self::is_entry_point(t)
                        || t == NODE_TYPE_RANDOM
                        || t == NODE_TYPE_DELAY
                        || t == NODE_TYPE_LATCH
                        || t == NODE_TYPE_FLIP_FLOP
                    {
                        return None;
                    }
                    let is_clear = t == NODE_TYPE_BLOCKER
                        && snapshot.blocked_links.get(neighbor as usize).copied()
                            == Some(cycle_node);
                    if is_clear {
                        if has_clear_link {
                            return None;
                        }
                        has_clear_link = true;
                    } else {
                        if has_write_link {
                            return None;
                        }
                        has_write_link = true;
                    }
                    if !used_heads.insert(neighbor) {
                        return None;
                    }
                    let offset = ((rev_idx + 1) % path_len) as u32;
                    let head_type = if is_clear {
                        CYCLE_HEAD_TYPE_CLEAR
                    } else if snapshot.node_type(cycle_node) == NODE_TYPE_LOGIC_XOR {
                        CYCLE_HEAD_TYPE_XOR_WRITE
                    } else {
                        CYCLE_HEAD_TYPE_WRITE
                    };
                    heads.push(HeadData {
                        node: neighbor,
                        head_type,
                        offset,
                    });
                }
            }
        }

        Some((heads, extra_nodes))
    }

    fn get_path_input_node(node_idx: u32, snapshot: &TopologySnapshot) -> Option<u32> {
        let t = snapshot.node_type(node_idx);
        if t == NODE_TYPE_DETECTOR {
            snapshot
                .detected_links
                .get(node_idx as usize)
                .copied()
                .flatten()
        } else if snapshot.back_links(node_idx).len() == 1 {
            Some(snapshot.back_links(node_idx)[0])
        } else {
            None
        }
    }

    fn is_path_candidate(
        node_idx: u32,
        snapshot: &TopologySnapshot,
        is_in_cycle: &[bool],
        head_types: &[u8],
        is_in_path: &[bool],
        source_paths_set: &[bool],
    ) -> bool {
        let idx = node_idx as usize;
        if is_in_path[idx] || is_in_cycle[idx] || source_paths_set[idx] {
            return false;
        }
        let t = snapshot.node_type(node_idx);
        if t != NODE_TYPE_PATH && t != NODE_TYPE_DETECTOR {
            return false;
        }
        let Some(b) = Self::get_path_input_node(node_idx, snapshot) else {
            return false;
        };
        let b_idx = b as usize;
        let bt = snapshot.node_type(b);
        if bt == NODE_TYPE_EMPTY
            || is_in_path[b_idx]
            || (is_in_cycle[b_idx] && head_types[b_idx] != CYCLE_HEAD_TYPE_READ)
        {
            return false;
        }
        for &back in snapshot.back_links(node_idx) {
            if snapshot.node_type(back) == NODE_TYPE_BLOCKER
                && snapshot.blocked_links.get(back as usize).copied() == Some(node_idx)
            {
                return false;
            }
        }
        true
    }

    fn discover_paths(
        snapshot: &TopologySnapshot,
        is_in_cycle: &[bool],
        head_types: &[u8],
    ) -> Vec<PathBuildPlan> {
        let n = snapshot.node_types.len();
        if n < MIN_PATH_NODES + 1 {
            return Vec::new();
        }

        let mut is_in_path = vec![false; n];
        let mut node_paths_count = vec![0u8; n];
        let mut source_paths_set = vec![false; n];
        let mut visited_epoch = vec![0u32; n];
        let mut processed_epoch = vec![0u32; n];
        let mut node_dists = vec![0u32; n];
        let mut epoch = 0u32;

        let mut queue: Vec<u32> = Vec::new();
        let mut internal_nodes: Vec<PathInternalNode> = Vec::new();
        let mut targets: Vec<PathTarget> = Vec::new();
        let mut plans = Vec::new();

        for start_node in 0..n as u32 {
            if processed_epoch[start_node as usize] != 0 {
                continue;
            }
            if !Self::is_path_candidate(
                start_node,
                snapshot,
                is_in_cycle,
                head_types,
                &is_in_path,
                &source_paths_set,
            ) {
                continue;
            }

            // Walk backward to the earliest candidate
            let mut curr = start_node;
            epoch += 1;
            let back_epoch = epoch;
            let mut walked_cycle = false;
            loop {
                if visited_epoch[curr as usize] == back_epoch {
                    walked_cycle = true;
                    break;
                }
                visited_epoch[curr as usize] = back_epoch;
                processed_epoch[curr as usize] = 1;
                if let Some(input) = Self::get_path_input_node(curr, snapshot) {
                    if Self::is_path_candidate(
                        input,
                        snapshot,
                        is_in_cycle,
                        head_types,
                        &is_in_path,
                        &source_paths_set,
                    ) {
                        curr = input;
                        continue;
                    }
                }
                break;
            }
            if walked_cycle {
                continue;
            }

            let Some(source_node) = Self::get_path_input_node(curr, snapshot) else {
                continue;
            };
            let s_idx = source_node as usize;
            let st = snapshot.node_type(source_node);
            if st == NODE_TYPE_EMPTY
                || (is_in_cycle[s_idx] && head_types[s_idx] != CYCLE_HEAD_TYPE_READ)
            {
                continue;
            }
            if is_in_path[curr as usize] {
                continue;
            }
            if node_paths_count[s_idx] >= 8 {
                continue;
            }

            // Forward BFS from entry_node
            queue.clear();
            internal_nodes.clear();
            targets.clear();
            epoch += 1;
            let tree_epoch = epoch;

            queue.push(curr);
            visited_epoch[curr as usize] = tree_epoch;
            node_dists[curr as usize] = 1;
            processed_epoch[curr as usize] = 1;

            let mut head = 0usize;
            let mut has_cycle = false;
            let mut max_delay = 1u32;

            while head < queue.len() {
                let node_idx = queue[head];
                head += 1;
                let dist = node_dists[node_idx as usize];
                if dist > max_delay {
                    max_delay = dist;
                }
                internal_nodes.push(PathInternalNode { node_idx, dist });

                let next_iter = snapshot
                    .links(node_idx)
                    .iter()
                    .copied()
                    .chain(snapshot.detectors(node_idx).iter().copied());

                for next in next_iter {
                    let nt = snapshot.node_type(next);
                    if nt == NODE_TYPE_EMPTY {
                        continue;
                    }
                    if nt == NODE_TYPE_DETECTOR
                        && Self::get_path_input_node(next, snapshot) != Some(node_idx)
                    {
                        continue;
                    }
                    if dist < MAX_PATH_DISTANCE
                        && Self::is_path_candidate(
                            next,
                            snapshot,
                            is_in_cycle,
                            head_types,
                            &is_in_path,
                            &source_paths_set,
                        )
                        && Self::get_path_input_node(next, snapshot) == Some(node_idx)
                    {
                        if visited_epoch[next as usize] == tree_epoch || next == source_node {
                            has_cycle = true;
                            break;
                        }
                        visited_epoch[next as usize] = tree_epoch;
                        node_dists[next as usize] = dist + 1;
                        processed_epoch[next as usize] = 1;
                        queue.push(next);
                    } else {
                        if next == source_node || visited_epoch[next as usize] == tree_epoch {
                            has_cycle = true;
                            break;
                        }
                        targets.push(PathTarget {
                            target_node: next,
                            delay: dist,
                        });
                    }
                }
                if has_cycle {
                    break;
                }
            }

            if has_cycle || internal_nodes.len() < MIN_PATH_NODES {
                continue;
            }

            source_paths_set[s_idx] = true;
            node_paths_count[s_idx] = node_paths_count[s_idx].saturating_add(1);
            for p in &internal_nodes {
                is_in_path[p.node_idx as usize] = true;
            }

            plans.push(PathBuildPlan {
                source_node,
                max_delay,
                targets: targets.clone(),
                internal_nodes: internal_nodes.clone(),
            });
        }

        plans
    }
}
