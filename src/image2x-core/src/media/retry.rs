//! Retry totals for the media queues.

/// The queue-wide retry count: one configured attempt plus every forced retry.
pub(crate) fn retry_count(requested: i64, forced: i64) -> i64 {
    requested.saturating_add(forced).saturating_sub(1).max(0)
}

#[cfg(test)]
mod tests {
    use super::retry_count;

    #[test]
    fn keeps_one_attempt_by_default() {
        assert_eq!(retry_count(1, 0), 0);
        assert_eq!(retry_count(6, 0), 5);
        assert_eq!(retry_count(3, 2), 4);
        assert_eq!(retry_count(0, 0), 0);
    }
}
