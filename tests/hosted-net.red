# hosted-net.red -- the offenders tests/check-hosted-net.sh finds on the head.
#
# One `key<TAB>finding` per line.  The check is green while exactly these are
# found: a new offender is red, and so is a line whose offender is gone (the
# owner landed, remove it).  The pass that lands the owner empties this file.
C1|wpe_contain_cli_text	HOSTCMD-NO-NETWORK-VS-D257: a profile names its own network
C1|wpe_contain_cli_text_web	HOSTCMD-NO-NETWORK-VS-D257: a profile names its own network
C1|wpe_contain_host_claude	HOSTCMD-NO-NETWORK-VS-D257: a profile names its own network
C1|wpe_contain_host_claude_web	HOSTCMD-NO-NETWORK-VS-D257: a profile names its own network
C1|wpe_contain_host_command	HOSTCMD-NO-NETWORK-VS-D257: a profile names its own network
C1|wpe_contain_local_model	HOSTCMD-NO-NETWORK-VS-D257: a profile names its own network
C2b|contain_endpoint_of	HOSTCMD-NO-NETWORK-VS-D257: a second reader of the profile's net
C2b|wpe_contain_egress_note	HOSTCMD-NO-NETWORK-VS-D257: a second reader of the profile's net
C3|we_ai.c:ai_claudecli_spawn	HOSTCMD-NO-NETWORK-VS-D257: the caller picks the network by the web switch
C3|we_ai.c:wpe_contain_cli_text_web	HOSTCMD-NO-NETWORK-VS-D257: the caller picks the network by the web switch
C3|we_ai_host.c:host_profile	HOSTCMD-NO-NETWORK-VS-D257: the caller picks the network by the web switch
C3|we_ai_host.c:wpe_contain_host_claude_web	HOSTCMD-NO-NETWORK-VS-D257: the caller picks the network by the web switch
C4|contain_script_add_hosts	CONTAIN-NET-TABLE-TRUNCATED: a route line that cannot fail the start
C10|HTTPS_PROXY	hosted-open-net C9: three lists spell the proxy variables
