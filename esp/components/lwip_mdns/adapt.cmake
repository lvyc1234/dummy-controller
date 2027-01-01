# Adapt only the build-tree copy of ESP-IDF 6.1.1's lwIP responder. Keep the
# upstream license intact and stop on source changes instead of patching loosely.
file(READ "${mdns_src}" mdns)
function(mdns_replace before after)
    string(FIND "${mdns}" "${before}" first)
    string(FIND "${mdns}" "${before}" last REVERSE)
    if(first EQUAL -1 OR NOT first EQUAL last)
        message(FATAL_ERROR "Review lwIP mDNS changes in ${mdns_src}. Expected one occurrence of: ${before}")
    endif()
    string(REPLACE "${before}" "${after}" mdns "${mdns}")
    set(mdns "${mdns}" PARENT_SCOPE)
endfunction()

# Address changes already restart the probe cycle via lwIP's netif callback.
# Only probe the families that have usable addresses, never count an empty round.
mdns_replace([=[  return mdns_pcb;
}]=] [=[  return mdns_pcb;
}

static int
mdns_valid_v6_count(struct netif *netif)
{
  int count = 0;
  for (int slot = 0; slot < LWIP_IPV6_NUM_ADDRESSES; ++slot) {
    if (ip6_addr_isvalid(netif_ip6_addr_state(netif, slot))) {
      ++count;
    }
  }
  return count;
}]=])

mdns_replace([=[#if LWIP_IPV4
      /*if ipv4 wait with probing until address is set*/
      if (!ip4_addr_isany_val(*netif_ip4_addr(netif)) &&
          mdns_send_probe(netif, &v4group) == ERR_OK)
#endif
      {
#if LWIP_IPV6
        if (mdns_send_probe(netif, &v6group) == ERR_OK)
#endif
        {
          mdns->state = MDNS_STATE_PROBING;
          mdns->sent_num++;
        }
      }]=] [=[      {
        const int v4 = !ip4_addr_isany_val(*netif_ip4_addr(netif));
        const int v6 = mdns_valid_v6_count(netif) != 0;
        const int ok4 = !v4 || mdns_send_probe(netif, &v4group) == ERR_OK;
        const int ok6 = !v6 || mdns_send_probe(netif, &v6group) == ERR_OK;
        if ((v4 || v6) && ok4 && ok6) {
          mdns->state = MDNS_STATE_PROBING;
          mdns->sent_num++;
        }
      }]=])

mdns_replace([=[    mdns_announce(netif, &v6group);
    mdns_start_multicast_timeouts_ipv6(netif);]=] [=[    if (mdns_valid_v6_count(netif)) {
      mdns_announce(netif, &v6group);
      mdns_start_multicast_timeouts_ipv6(netif);
    }]=])

# A querier knowing the link-local address still needs other AAAA records.
mdns_replace([=[            /* TODO this clears all AAAA responses if first addr is set as known */]=]
             [=[            mdns_valid_v6_count(netif) == 1 &&
            ip6_addr_isvalid(netif_ip6_addr_state(netif, 0)) &&]=])
mdns_replace("#define MDNS_PROBE_TIEBREAK_MAX_ANSWERS          5"
             "#define MDNS_PROBE_TIEBREAK_MAX_ANSWERS (LWIP_IPV6_NUM_ADDRESSES + MDNS_MAX_SERVICES + 2)")

# DNS-SD TXT strings have an octet length. A 63-byte label plus 'host=' and
# '.local' exceeds the domain-label limit, but fits in the TXT buffer.
mdns_replace([=[  /* Use a mdns_domain struct to store txt chunks since it is the same encoding */
  return mdns_domain_add_label(&service->txtdata, txt, txt_len);]=]
             [=[  struct mdns_domain *data = &service->txtdata;
  if ((txt_len && !txt) || data->length + 1U + txt_len > sizeof(data->name)) {
    return ERR_VAL;
  }
  data->name[data->length++] = txt_len;
  if (txt_len) {
    MEMCPY(data->name + data->length, txt, txt_len);
    data->length += txt_len;
  }
  return ERR_OK;]=])

# A disconnect can tear down the interface even while a multicast cooldown
# or delayed response is pending. These callbacks dereference netif_mdns_data.
set(cancel "")
foreach(family IN ITEMS 4 6)
    foreach(callback IN ITEMS multicast_timeout_reset multicast_probe_timeout_reset
                              multicast_timeout_25ttl_reset send_multicast_msg_delayed
                              send_unicast_msg_delayed)
        string(APPEND cancel "  sys_untimeout(mdns_${callback}_ipv${family}, netif);\n")
    endforeach()
endforeach()
mdns_replace([=[  sys_untimeout(mdns_probe_and_announce, netif);

  for (i = 0; i < MDNS_MAX_SERVICES; i++) {]=]
             "  sys_untimeout(mdns_probe_and_announce, netif);\n${cancel}\n  for (i = 0; i < MDNS_MAX_SERVICES; i++) {")
# A truncated question owns a pbuf and its own timeout. Keep its cleanup path.
mdns_replace("  mdns_handle_question(pkt, from);"
             "  if (from && NETIF_TO_HOST(from)) {\n    mdns_handle_question(pkt, from);\n  }")

# Leave the HTTPS server running if memory or the multicast port is unavailable.
mdns_replace([=[  LWIP_ASSERT("Failed to allocate pcb", mdns_pcb != NULL);]=]
             "  if (mdns_pcb == NULL) { return; }")
mdns_replace([=[  LWIP_ASSERT("Failed to bind pcb", res == ERR_OK);]=]
             "  if (res != ERR_OK) { udp_remove(mdns_pcb); mdns_pcb = NULL; return; }")
mdns_replace([=[  res = mld6_joingroup_netif(netif, ip_2_ip6(&v6group));
  if (res != ERR_OK) {
    goto cleanup;]=]
             [=[  res = mld6_joingroup_netif(netif, ip_2_ip6(&v6group));
  if (res != ERR_OK) {
    igmp_leavegroup_netif(netif, ip_2_ip4(&v4group));
    goto cleanup;]=])

file(CONFIGURE OUTPUT "${mdns_copy}" CONTENT "${mdns}" @ONLY NEWLINE_STYLE UNIX)
