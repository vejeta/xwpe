rule "gen-rowfind-fold_standin_range_from_requires_the_value_must_denote_a_number"
  tier: pure
  effect: pure
  given:
  when: call precondition "The value must denote a number."
  then:
    throw "The value must denote a number."
  contracts:
    pre: call requires "The value must denote a number."
  examples: