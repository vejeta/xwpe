rule "gen-rowfind-fold_check_one_image_requires_the_sequence_must_not_be_empty"
  tier: pure
  effect: pure
  given:
  when: call precondition "The sequence must not be empty."
  then:
    throw "The sequence must not be empty."
  contracts:
    pre: call requires "The sequence must not be empty."
  examples: