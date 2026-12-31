use crate::compiler::ButtonCell;
use crate::consts::*;
use crate::state::GraphState;
use crate::world::{WorldSink, WorldSource};

pub struct GraphSync;

impl GraphSync {
    pub fn sync_signals_to_world<S: WorldSink>(
        sink: &mut S,
        state: &mut GraphState,
        chunk_count: usize,
    ) -> usize {
        let mut updated_signals_count = 0;
        let mut changes = [(0usize, 0u8); 256];
        for chunk_idx in 0..chunk_count {
            let mut changes_len = 0usize;

            for local_idx in 0..256 {
                let node_idx = state.chunks[chunk_idx].nodes[local_idx];
                if node_idx == u32::MAX {
                    continue;
                }
                let n_idx = node_idx as usize;
                let current_signal = {
                    let cold = &state.cold_nodes[n_idx];
                    if !cold.is_in_cycle && !cold.is_in_path {
                        state.nodes[n_idx].signal
                    } else {
                        state.get_node_signal(node_idx)
                    }
                };
                let last_signal = state.render_signals[n_idx];
                if current_signal != last_signal {
                    state.render_signals[n_idx] = current_signal;
                    changes[changes_len] = (local_idx, current_signal);
                    changes_len += 1;
                }
            }

            if changes_len > 0 {
                sink.sync_chunk_changes(chunk_idx as u32, &changes[..changes_len]);
                updated_signals_count += changes_len;
            }
        }
        updated_signals_count
    }

    pub fn sync_buttons_from_world<W: WorldSource>(
        world: &W,
        state: &mut GraphState,
        buttons: &[ButtonCell],
    ) {
        for button in buttons {
            let node_idx = button.node_idx;
            let current_signal = state.get_node_signal(node_idx);
            let (is_held, is_click) = world.inspect_button(
                button.chunk_idx,
                button.local_idx,
                button.arrow_type,
                current_signal,
            );

            if button.arrow_type == 21 {
                if is_click {
                    state.set_node_signal(node_idx, NODE_SIGNAL_ACTIVE);
                    state.render_signals[node_idx as usize] = NODE_SIGNAL_ACTIVE;
                }
            } else if button.arrow_type == 24 && (is_held || is_click) {
                state.set_node_signal(node_idx, NODE_SIGNAL_ACTIVE);
                state.render_signals[node_idx as usize] = NODE_SIGNAL_ACTIVE;
            }
        }
    }
}
