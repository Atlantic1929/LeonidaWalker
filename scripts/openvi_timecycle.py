"""The game's weather and time of day settings.

  common/data/timecycle/w_*.xml           one weather each: every setting at 13 hours of the day (region GLOBAL)
  common/data/levels/americas/time.xml    those hours, and how to blend from one to the next
  common/data/timecycle/*mods*.xml        modifiers: a few settings laid over the weather's, or a list of other modifiers.
                                          Rooms name theirs (openvi_interiors.rooms); missions and cutscenes switch on others
"""
import re

FOLDER = 'common/data/timecycle/'
# the settings the world view reads (sky.cpp names the same ones)
WANTED = ('light_dir_col_r light_dir_col_g light_dir_col_b light_dir_mult '
          'sky_new_planet_radius sky_new_karman_line sky_new_intensity_multiscattering sky_new_multiscattering_angle_offset '
          'sky_new_multiscattering_extra_boost sky_new_ray_density_scale sky_new_ray_scattering_intensity sky_new_ray_scattering_col_r '
          'sky_new_ray_scattering_col_g sky_new_ray_scattering_col_b sky_new_mie_density_scale sky_new_mie_phase_eccentricity '
          'sky_new_mie_scattering_intensity sky_new_mie_scattering_col_r sky_new_mie_scattering_col_g sky_new_mie_scattering_col_b '
          'sky_new_mie_absorption_intensity sky_new_mie_absorption_col_r sky_new_mie_absorption_col_g sky_new_mie_absorption_col_b '
          'sky_new_ozo_0_width sky_new_ozo_0_constant sky_new_ozo_0_linear sky_new_ozo_1_constant sky_new_ozo_1_linear '
          'sky_new_ozo_extinction_intensity sky_new_ozo_extinction_col_r sky_new_ozo_extinction_col_g sky_new_ozo_extinction_col_b '
          'sky_scattering_sun_illuminance sky_scattering_sun_intensity_multiplier sky_scattering_moon_illuminance '
          'sky_scattering_moon_intensity_multiplier sky_scattering_sun_col_r sky_scattering_sun_col_g sky_scattering_sun_col_b '
          'sky_scattering_moon_col_r sky_scattering_moon_col_g sky_scattering_moon_col_b '
          'sky_air_glow_base_color_r sky_air_glow_base_color_g sky_air_glow_base_color_b sky_air_glow_base_intensity '
          'sky_sun_disc_size sky_moon_disc_size sky_moon_col_r sky_moon_col_g sky_moon_col_b '
          'local_atmosphere_fog_density local_atmosphere_fog_height local_atmosphere_fog_falloff local_atmosphere_haze_phase_anisotropy').split()


def timecycle(browser):
    """{'hours': [...], 'ease': [...], 'fields': [...], 'weathers': [{'name', 'v': [[13 numbers] per field]}]}"""
    def text(path):
        node = browser.resolve(path)
        return bytes(node.archive.read(node.entry)).decode('utf8', 'replace')

    samples = re.findall(r'<sample [^>]*?hour="(\d+)"[^>]*?interpolation_type="(\w+)"', text('common/data/levels/americas/time.xml'))
    names = [n.lower().replace('.xml', '') for n in re.findall(r'TIMECYCLE/(W_\w+\.XML)', text('common/data/levels/americas/weather.xml'), re.I)]
    out = []
    for name in dict.fromkeys(names):
        if name == 'w_calibration':
            continue
        try:
            body = text(FOLDER + name + '.xml')
        except Exception:                       # listed but not in the archives
            continue
        body = body[body.index('<region name="GLOBAL">'):]
        body = body[:body.index('</region>')]
        got = {k: [float(x) for x in v.split()] for k, v in re.findall(r'<(\w+)>([^<]*)</', body)}
        if all(len(got.get(k, ())) == len(samples) for k in WANTED):
            out.append({'name': name[2:].replace('_', ' ').capitalize(), 'v': [got[k] for k in WANTED]})
    return {'hours': [int(h) for h, _ in samples], 'ease': [e for _, e in samples], 'fields': WANTED, 'weathers': out}


def _joaat(s):
    h = 0
    for c in s.lower().encode():
        h = (h + c) * 1025 & 0xffffffff
        h ^= h >> 6
    h = h * 9 & 0xffffffff
    h ^= h >> 11
    return h * 32769 & 0xffffffff


def modifiers(browser, paths, wanted):
    """{hash: (name, {setting: value})} of the wanted modifiers, the ones they list included. Settings that change with the
    season ('axis') are left out."""
    rows = {}
    for path in sorted(p for p in paths if p.lower().startswith(FOLDER) and 'mods' in p.lower() and p.lower().endswith('.xml')):
        node = browser.resolve(path)
        text = bytes(node.archive.read(node.entry)).decode('utf8', 'replace')
        for m in re.finditer(r'<modifier\s+name="([^"]+)"[^>]*?(?:/>|>(.*?)</modifier>)', text, re.S):
            rows[_joaat(m[1])] = (m[1], m[2] or '')

    def flat(h, above=()):
        out = {}
        if h in rows and h not in above:
            for other in re.findall(r'<item>([^<]+)</item>', rows[h][1]):
                out.update(flat(_joaat(other.strip()), above + (h,)))
            body = re.sub(r'<axis.*?</axis>', '', rows[h][1], flags=re.S)
            out.update((k, float(v)) for k, v in re.findall(r'<([a-z]\w*)>\s*(-?[0-9.]+)[-0-9. ]*</', body))
        return out
    return {h: (rows[h][0], flat(h)) for h in wanted if h in rows}
