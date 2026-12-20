from pathlib import Path
s=Path('esp32/main/muse_glue.c').read_text()
start=s.index('void muse_glue_led_state')
end=s.index('// Pairing, provisioning',start)
block=s[start:end]
assert 'muse_avatar_clear' not in block
assert 'muse_avatar_pairing_changed' in block
print('PASS transient auth/profile state preserves avatar cache')
