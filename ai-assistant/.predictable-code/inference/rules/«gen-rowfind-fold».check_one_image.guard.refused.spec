rule "«gen-rowfind-fold»_check_one_image_guard_refused"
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