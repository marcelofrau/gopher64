// UWP-PORT: JSON-pointer helpers behind gopher64_uwp_config_get_int/set_int (entry.rs), kept
// free of crate dependencies so they can be tested on the desktop. (D-02)

/// A boolean (as 0/1) or integer JSON value.
pub fn int_of(value: &serde_json::Value) -> Option<i64> {
    value.as_bool().map(i64::from).or_else(|| value.as_i64())
}

/// Replaces an existing boolean or integer at `pointer`, keeping its JSON type.
pub fn set_int(root: &mut serde_json::Value, pointer: &str, value: i64) -> bool {
    match root.pointer_mut(pointer) {
        Some(slot @ serde_json::Value::Bool(_)) => *slot = serde_json::Value::Bool(value != 0),
        Some(slot @ serde_json::Value::Number(_)) => *slot = serde_json::Value::from(value),
        _ => return false,
    }
    true
}

#[cfg(test)]
mod tests {
    use super::{int_of, set_int};

    #[test]
    fn keeps_json_types_and_rejects_unknown_keys() {
        let mut root = serde_json::json!({"video": {"upscale": 1, "scaling_filter": 0, "crt": false}, "input": {"enabled": [true, false]}});
        assert!(set_int(&mut root, "/video/upscale", 4));
        assert!(set_int(&mut root, "/video/scaling_filter", 1));
        assert!(set_int(&mut root, "/video/crt", 1));
        assert!(set_int(&mut root, "/input/enabled/1", 1));
        assert!(!set_int(&mut root, "/video/missing", 1));
        assert!(!set_int(&mut root, "/video", 1));
        assert_eq!(root["video"]["upscale"], 4);
        assert_eq!(root["video"]["scaling_filter"], 1);
        assert_eq!(root["video"]["crt"], true);
        assert_eq!(int_of(&root["input"]["enabled"][1]), Some(1));
    }
}
