rule "gen-rowfind-fold_standin_range_from_requires_the_key_must_be_held_before_it_is_removed"
  tier: pure
  effect: pure
  given:
  when: call precondition "The key must be held before it is removed."
  then:
    throw "The key must be held before it is removed."
  contracts:
    pre: call requires "The key must be held before it is removed."
  examples: