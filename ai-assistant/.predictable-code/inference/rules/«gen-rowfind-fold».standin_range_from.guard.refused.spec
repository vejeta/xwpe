rule "«gen-rowfind-fold»_standin_range_from_guard_refused"
  tier: pure
  effect: pure
  given:
  when: true
  then:
    throw "Refused"
  examples:
    example "guard trips":
      inputs:
      expected: error "Refused"