rule "«gen-rowfind-fold»_main_inherits_«gen-rowfind-fold»_standin_range_from_refused"
  tier: pure
  effect: pure
  given:
  when: call standin_range_from_would_throw "Refused"
  then:
    throw "Refused"
  examples:
    example "caller hits «gen-rowfind-fold».standin_range_from guard":
      inputs:
      expected: error "Refused"