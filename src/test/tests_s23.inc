// tests_s23.inc (stage 23, mod 20.0): the steamlog setting (Steam logging wrappers inside role = menu). Included at the end of test.c.
static const char *s23_role, *s23_sl; static int s23_env(const char *n, char *o, size_t cap) {
    if (!strcmp(n, "ZAR_ROLE") && s23_role) { snprintf(o, cap, "%s", s23_role); return 1; }
    if (!strcmp(n, "ZAR_STEAMLOG") && s23_sl) { snprintf(o, cap, "%s", s23_sl); return 1; }
    return 0; }
static Cfg s23_load(const char *ini, const char *role, const char *sl) { Cfg c; s23_role = role; s23_sl = sl; modcfg_load(&c, ini, s23_env, NULL, 0); s23_role = s23_sl = NULL; return c; }
static void t_s23_all(void) {
    printf("-- stage 23 tests (steamlog, mod 20.0) --\n");
    Cfg c;
    c = s23_load("role = menu\n", NULL, NULL);                       CHECK(c.steamlog == 1 && steamlog_active(&c) && !strcmp(c.src[22], "default"), "S23 role menu: steamlog defaults to 1 (src %s)", c.src[22]);
    c = s23_load("role = menu\nsteamlog = 0\n", NULL, NULL);         CHECK(c.steamlog == 0 && !steamlog_active(&c) && !strcmp(c.src[22], "ini"), "S23 role menu, ini steamlog = 0: off");
    c = s23_load("role = menu\nsteamlog = 1\n", NULL, NULL);         CHECK(c.steamlog == 1 && steamlog_active(&c), "S23 role menu, ini steamlog = 1: on");
    c = s23_load("role = menu\nSteamLog=0 \r\n", NULL, NULL);        CHECK(c.steamlog == 0, "S23 key is case-insensitive, trailing blanks ignored");
    c = s23_load("role = menu\nsteamlog = 0\n", NULL, "1");          CHECK(c.steamlog == 1 && steamlog_active(&c) && !strcmp(c.src[22], "env"), "S23 ZAR_STEAMLOG=1 beats ini 0");
    c = s23_load("role = menu\nsteamlog = 1\n", NULL, "0");          CHECK(c.steamlog == 0 && !steamlog_active(&c), "S23 ZAR_STEAMLOG=0 beats ini 1");
    c = s23_load(NULL, "menu", NULL);                                CHECK(c.steamlog == 1 && steamlog_active(&c), "S23 ZAR_ROLE=menu, nothing else: on");
    c = s23_load(NULL, "menu", "0");                                 CHECK(!steamlog_active(&c), "S23 ZAR_ROLE=menu + ZAR_STEAMLOG=0: off");
    c = s23_load("role = menu\nsteamlog = banana\n", NULL, NULL);    CHECK(c.steamlog == 1, "S23 an odd value on a default-on setting stays on (only a leading 0 switches it off)");
    c = s23_load("role = menu\nsteamlog = off\n", NULL, NULL);       CHECK(c.steamlog == 1, "S23 'off' is not '0': stays on (documented: use 0)");
    static const char *const others[] = { "host", "guest", "passive", "off", "steam-observe", "bogus" };
    for (int i = 0; i < 6; i++) {
        c = s23_load(NULL, others[i], NULL);                         CHECK(c.steamlog == 0 && !steamlog_active(&c), "S23 role %s: steamlog defaults to 0", others[i]);
        c = s23_load("steamlog = 1\n", others[i], NULL);             CHECK(c.steamlog == 1 && !steamlog_active(&c), "S23 role %s: an explicit steamlog = 1 is recorded but never acted on (only role menu runs it)", others[i]);
        c = s23_load(NULL, others[i], "1");                          CHECK(!steamlog_active(&c), "S23 role %s + ZAR_STEAMLOG=1: not active", others[i]);
    }
    c = s23_load("steamlog = 1\nrole = off\n", NULL, NULL);          CHECK(c.role_id == ROLE_OFF && !steamlog_active(&c), "S23 role off stays inert even with steamlog = 1");
    c = s23_load("role = menu\n", NULL, NULL);                       CHECK(c.role_id == ROLE_MENU && c.overlay == 1 && c.game_port == 27015 && c.messages == 1 && c.cursors == 1, "S23 other settings unchanged by the new key");
    c = s23_load("role = steam-observe\n", NULL, NULL);              CHECK(c.role_id == ROLE_STEAM_OBSERVE && c.role_known, "S23 role steam-observe parses as before");
    c = s23_load("role = host\nkey = abc\n", NULL, NULL);            CHECK(c.role_id == ROLE_HOST && c.steamlog == 0 && !strcmp(c.key, "abc"), "S23 role host: default behaviour unchanged");
    // wire tag rename (mod 20.0): the new preamble parses, the old one (mod 19.0 and older) is refused as "not ours" and recognised as legacy, protocol numbers differ
    { uint8_t f[DOOR_DATA_LEN]; DoorHdr h; uint32_t n = door_enc_ctl(f); CHECK(!memcmp(f, "ZMPL", 4) && f[4] == 20 && f[5] == 0 && DOOR_PROTO == 20 && door_parse(f, n, &h) == DOOR_OK && h.type == DOOR_T_CTL, "S23 new control preamble is ZMPL + protocol 20 and parses");
      n = door_enc_data(f, 0x1122334455667788ull); CHECK(!memcmp(f, "ZMPL", 4) && door_parse(f, n, &h) == DOOR_OK && h.type == DOOR_T_DATA && h.nonce == 0x1122334455667788ull, "S23 new data preamble parses");
      uint8_t old[DOOR_DATA_LEN] = { 'Z', 'C', 'O', 'P', 19, 0, DOOR_T_CTL, 0 };
      CHECK(door_parse(old, 8, &h) == DOOR_BAD && door_is_legacy(old, 8) && door_is_legacy(old, 4) && !door_is_legacy(old, 3) && !door_is_legacy(f, 8), "S23 an old (mod 19) control preamble is refused at once as DOOR_BAD and recognised as legacy");
      for (size_t k = 1; k <= 8; k++) CHECK(door_parse(old, k, &h) == DOOR_BAD || k < 2, "S23 old preamble prefix of %zu bytes: decided as soon as the 2nd byte differs", k);
      uint8_t ack[DOOR_ACK_LEN]; door_enc_ack(ack, DOOR_ACK_OK); int st = -1; unsigned pr = 0; CHECK(door_parse_ack(ack, 8, &st, &pr) == DOOR_OK, "S23 new ack parses");
      uint8_t oack[DOOR_ACK_LEN] = { 'Z', 'C', 'O', 'P', 19, 0, 0, 0 }; CHECK(door_parse_ack(oack, 8, &st, &pr) == DOOR_BAD, "S23 an old host's ack is 'not a compatible host' (bad magic)");
      f[4] = 19; CHECK(door_parse(f, 8, &h) == DOOR_VERSION && h.proto == 19, "S23 the new tag with protocol 19 is a version verdict"); }
}