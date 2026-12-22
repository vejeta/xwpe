rule "gen-rowfind-fold_standin_range_from_ensures_match_is_present"
  tier: pure
  effect: pure
  given:
  when: call precondition "match is present"
  then:
  contracts:
    pre: call ensures "match is present"
  examples: