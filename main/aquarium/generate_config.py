"""Compile the editable aquarium JSON files into firmware data tables."""

import json
from pathlib import Path
import re
import sys


def number(value, low, high, *, integer=False):
    expected = (int,) if integer else (int, float)
    if type(value) not in expected or not low <= value <= high:
        raise ValueError(f"expected a {'whole ' if integer else ''}number in {low}..{high}, got {value!r}")
    return value


def float_literal(value):
    return f"{float(value)!r}f"


def color(value):
    if not isinstance(value, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", value):
        raise ValueError(f"expected a #RRGGBB color, got {value!r}")
    return "0x" + value[1:]


def string(value):
    if not isinstance(value, str) or not value.strip() or not value.isprintable():
        raise ValueError(f"expected nonempty text, got {value!r}")
    return json.dumps(value, ensure_ascii=False)


def catalog_indexes(catalog):
    builtin = {"whale", "yellow_reef_fish", "goldfish", "clownfish", "rummy_nose_tetra"}
    missing = builtin - catalog.keys()
    if missing:
        raise ValueError(f"missing firmware fish IDs: {', '.join(sorted(missing))}")
    indexes = {key: key.upper() for key in builtin}
    for i, key in enumerate(key for key in catalog if key not in builtin):
        indexes[key] = f"FISH_BUILTIN_SPECIES_COUNT + {i}"
    return indexes


def fish_table(catalog, indexes, shapes):
    rows = []
    source_ids = set()
    reefglass_ids = set()
    for key, fish in catalog.items():
        if not re.fullmatch(r"[a-z][a-z0-9_]*", key):
            raise ValueError(f"invalid fish ID: {key!r}")
        if len(key) >= 40:
            raise ValueError(f"{key}: species ID must fit in the aquarium save format")
        if "source_id" in fish:
            source_id = fish["source_id"]
            if source_id in source_ids:
                raise ValueError(f"duplicate source ID: {source_id!r}")
            source_ids.add(source_id)
        if "reefglass_id" in fish:
            reefglass_id = fish["reefglass_id"]
            if not re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", reefglass_id) or reefglass_id in reefglass_ids:
                raise ValueError(f"{key}: invalid or duplicate Reefglass ID: {reefglass_id!r}")
            reefglass_ids.add(reefglass_id)
            if "shape" not in fish:
                raise ValueError(f"{key}: missing Reefglass fish illustration")
        speed, growth = fish["speed"], fish["growth"]
        minimum = number(growth["min_width_px"], 12, 118, integer=True)
        maximum = number(growth["max_width_px"], minimum + 2, 120, integer=True)
        if minimum % 2 or maximum % 2:
            raise ValueError(f"{key}: width limits must be even")
        cruise = number(speed["cruise_px_per_second"], 1, 200)
        fields = {"id": string(key)}
        shape = fish.get("shape", "generic")
        if shape not in shapes:
            raise ValueError(f"{key}: unknown shape {shape!r}")
        fields["shape"] = f"&shape_{shape}"
        fields["art_height_percent"] = number(fish.get("art_height_percent", 100), 65, 140, integer=True)
        if "palette" in fish:
            palette = fish["palette"]
            if palette.keys() != {"body", "fin", "marking"}:
                raise ValueError(f"{key}: palette must include body, fin, and marking")
            fields["palette"] = "{ " + ", ".join(f".{paint} = {color(palette[paint])}"
                                                  for paint in ("body", "fin", "marking")) + " }"
            fields["has_palette"] = "true"
        motion = fish.get("swim_profile", {})
        tuning = {
            "stroke_hz": (1.1, 0.1, 4), "pulse": (0.25, 0, 0.7),
            "body_wave": (7, 0, 20), "fin_flutter": (4, 0, 10),
            "depth_range": (34, 0, 150), "home_radius": (0, 0, 512),
        }
        values = {}
        for field, (default, low, high) in tuning.items():
            integer = field in ("depth_range", "home_radius")
            value = number(motion.get(field, default), low, high, integer=integer)
            values[field] = value if integer else float_literal(value)
        fields["motion"] = "{ " + ", ".join(f".{key} = {value}" for key, value in values.items()) + " }"
        fields.update({field: string(fish[field]) for field in ("common_name", "kind", "water", "swimming")})
        for field in ("source_id", "scientific_name", "water_layer", "social"):
            if field in fish:
                fields[field] = string(fish[field])
        if "min_group" in fish:
            fields["min_group"] = number(fish["min_group"], 1, 255, integer=True)
        if "adult_length_cm" in fish:
            fields["adult_length_cm"] = float_literal(number(fish["adult_length_cm"], 0.1, 4000))
        fields.update(
            min_size=minimum // 2, max_size=maximum // 2,
            growth_per_pellet=float_literal(number(growth["width_gain_per_pellet_px"], 0.01, 20) / 2),
            shrink_per_hour=float_literal(number(growth["width_loss_per_hour_px"], 0.01, 20) / 2),
            daily_limit=number(growth["daily_pellet_limit"], 1, 255, integer=True),
            cruise_speed=float_literal(cruise),
            chase_speed=float_literal(number(speed["chase_px_per_second"], cruise, 250)),
        )
        rows.append(f"    [{indexes[key]}] = {{\n{initializers(fields, 8)}\n    }},")
    return ("const fish_profile_t fish_catalog[] = {\n" + "\n".join(rows) + "\n};\n"
            "const size_t fish_catalog_count = sizeof(fish_catalog) / sizeof(fish_catalog[0]);")


def initializers(fields, indent):
    return "\n".join(f"{' ' * indent}.{name} = {value}," for name, value in fields.items())


def roster_table(roster, catalog, indexes):
    # NVS saves growth in this slot order. JSON object key order is irrelevant.
    slots = ("tide", "bubbles", "ruby", "pippin")
    if roster.keys() != set(slots):
        raise ValueError(f"resident slots must be: {', '.join(slots)}")
    rows = []
    for slot in slots:
        resident = roster[slot]
        species = resident["species"]
        if species not in catalog or "shape" not in catalog[species]:
            raise ValueError(f"{slot}: no resident sprite for species {species!r}")
        bounds = catalog[species]["growth"]
        width = number(resident["starting_width_px"], bounds["min_width_px"],
                       bounds["max_width_px"], integer=True)
        if width % 2:
            raise ValueError(f"{slot}: starting_width_px must be even")
        spawn = resident["spawn"]
        fields = dict(
            name=string(resident["name"]), species=indexes[species], starting_size=width // 2,
            x=number(spawn["x"], 0, 1023, integer=True),
            y=number(spawn["y"], 0, 599, integer=True),
            direction={"left": -1, "right": 1}[spawn["facing"]],
            cruising_depth=number(resident["cruising_depth"], 0, 599, integer=True),
            phase=float_literal(number(resident["phase_radians"], 0, 6.284)),
        )
        for key in ("body", "fin", "marking"):
            fields[key] = color(resident["colors"][key])
        rows.append(f"    {{\n{initializers(fields, 8)}\n    }},")
    return ("const fish_resident_t fish_roster[AQUARIUM_RESIDENT_COUNT] = {\n"
            + "\n".join(rows) + "\n};")


def shape_point(values, *, animated=False):
    if not isinstance(values, list) or len(values) not in (2, 3):
        raise ValueError("shape point must be [x, y] or [x, y, true]")
    if len(values) == 3 and (not animated or values[2] is not True):
        raise ValueError("only layer points can be marked for tail animation")
    return (number(values[0], -250, 250, integer=True),
            number(values[1], -180, 180, integer=True), len(values) == 3)


def point_literal(point):
    x, y, tail = point
    return f"{{ {x}, {y}, {str(tail).lower()} }}"


def paint(value):
    if value in ("body", "fin", "marking", "back", "belly"):
        return f"FISH_PAINT_{value.upper()}", 0
    return "FISH_PAINT_FIXED", color(value)


def shape_table(shapes):
    if not shapes:
        raise ValueError("at least one fish shape is required")
    declarations = []
    for key, shape in shapes.items():
        if not re.fullmatch(r"[a-z][a-z0-9_]*", key):
            raise ValueError(f"invalid shape ID: {key!r}")
        body = [shape_point(point) for point in shape["body"]]
        if len(body) < 3:
            raise ValueError(f"{key}: the body needs at least three vertices")
        area = sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(body, body[1:] + body[:1]))
        if area == 0:
            raise ValueError(f"{key}: the body outline has no area")
        eye, mouth = shape_point(shape["eye"]), shape_point(shape["mouth"])
        eye_paint, eye_color = paint(shape["eye_color"])
        sway = number(shape.get("tail_sway", 0), 0, 40, integer=True)
        extension = round(number(shape.get("tail_extension_px", 0), 0, 15) * 100)
        body_name = f"shape_{key}_body"
        declarations.append(
            f"static const fish_shape_point_t {body_name}[] = {{ "
            + ", ".join(map(point_literal, body)) + " };"
        )
        rows, bounds = [], body + [eye, mouth]
        layers = shape["layers"]
        if layers.count("body") != 1:
            raise ValueError(f"{key}: include exactly one body layer")
        for i, layer in enumerate(layers):
            is_lines = False
            opacity = 100
            flutter = False
            if layer == "body":
                points, point_array = body, body_name
                layer_paint, layer_color = paint("body")
            else:
                is_lines = "lines" in layer
                flutter = layer.get("fin_flutter", False)
                if type(flutter) is not bool:
                    raise ValueError(f"{key}: fin_flutter must be true or false")
                if is_lines == ("polygon" in layer):
                    raise ValueError(f"{key}: each layer must define lines or a polygon")
                if is_lines:
                    segments = layer["lines"]
                    if not segments or any(len(segment) != 2 for segment in segments):
                        raise ValueError(f"{key}: line segments need two endpoints")
                    points = [shape_point(point, animated=True) for segment in segments for point in segment]
                    opacity = number(layer.get("opacity", 100), 0, 100, integer=True)
                else:
                    points = [shape_point(point, animated=True) for point in layer["polygon"]]
                    if len(points) < 3:
                        raise ValueError(f"{key}: a polygon needs at least three vertices")
                layer_paint, layer_color = paint(layer["color"])
                point_array = f"shape_{key}_layer_{i}"
                declarations.append(
                    f"static const fish_shape_point_t {point_array}[] = {{ "
                    + ", ".join(map(point_literal, points)) + " };"
                )
                bounds.extend(points)
            fields = dict(points=point_array, count=len(points), paint=layer_paint, color=layer_color,
                          opacity=round(opacity * 255 / 100), lines=str(is_lines).lower(),
                          fin_flutter=str(flutter).lower())
            rows.append(f"    {{\n{initializers(fields, 8)}\n    }},")
        layer_array = f"shape_{key}_layers"
        declarations.append(f"static const fish_shape_layer_t {layer_array}[] = {{\n" + "\n".join(rows) + "\n};")
        fields = dict(
            body=body_name, body_count=len(body), layers=layer_array, layer_count=len(rows),
            eye=point_literal(eye), mouth=point_literal(mouth), eye_paint=eye_paint, eye_color=eye_color,
            tail_sway=sway, tail_extension_hundredths=extension,
            half_width=max(abs(x) + (sway if tail else 0) for x, _, tail in bounds),
            half_height=max(abs(y) for _, y, _ in bounds),
        )
        declarations.append(f"static const fish_shape_t shape_{key} = {{\n{initializers(fields, 4)}\n}};")
    return "\n\n".join(declarations)


def tank_profile(index, key, profile):
    if not re.fullmatch(r"[a-z][a-z0-9_]{0,46}", key):
        raise ValueError(f"invalid tank profile ID: {key!r}")
    prefix = f"tank_{index}"
    name = profile.get("menu_name", profile.get("display_name", key.replace("_", " ").title()))
    if not isinstance(name, str) or not name.isascii():
        raise ValueError(f"{key}: set an ASCII menu_name for the device font")
    bg, floor = profile["background"], profile["floor"]
    plants, coral, rocks = profile["seaweed"], profile["coral"], profile["rocks"]
    palette = [color(value) for value in floor["pebble_colors"]]
    rock_colors = [color(value) for value in rocks["colors"]]
    if len(rock_colors) != 4:
        raise ValueError("rocks need four colors")
    if plants["ribbon_width"] not in ("wide", "slim"):
        raise ValueError("seaweed ribbon_width must be wide or slim")

    floor_y = number(floor["y"], 300, 590, integer=True)
    fields = dict(
        id=string(key), name=string(name),
        background_top=color(bg["top"]), background_bottom=color(bg["bottom"]),
        floor_y=floor_y, floor_color=color(floor["base_color"]),
        pebble_shadow=color(floor["pebble_shadow"]),
        pebble_count=len(palette), slim_ribbons=str(plants["ribbon_width"] == "slim").lower(),
        coral_base=color(coral["base_color"]), coral_tip=color(coral["tip_color"]),
        rock_colors="{ " + ", ".join(rock_colors) + " }",
    )
    for key in ("ribbon_shade", "ribbon_light", "secondary_shade", "secondary_light",
                "stalk_color", "leaf_light", "leaf_shade"):
        fields[key] = color(plants[key])

    declarations = []
    if palette:
        symbol = prefix + "_pebbles"
        declarations.append(f"static const uint32_t {symbol}[] = {{ " + ", ".join(palette) + " };")
        fields["pebble_colors"] = symbol
    x = ("x", 0, 1023)
    height = ("height", 1, floor_y)
    floor_offset = ("floor_offset", 0, 599 - floor_y)
    arrays = (
        ("ribbon", plants["ribbons"], (x, height, ("lean", -100, 100))),
        ("stem", plants["stems"], (x, height, ("phase", -100, 100))),
        ("coral", coral["placements"], (x, floor_offset, ("direction", -1, 1))),
        ("rock", rocks["placements"], (x, floor_offset, ("width", 1, 1024), height)),
    )
    for name, records, schema in arrays:
        plural = name + "s"
        if records:
            rows = []
            for record in records:
                values = {}
                for key, low, high in schema:
                    value = number(record[key], low, high, integer=key != "phase")
                    if key == "direction" and not value:
                        raise ValueError("coral direction must be -1 or 1")
                    values[key] = float_literal(value) if key == "phase" else value
                rows.append("    { " + ", ".join(f".{key} = {value}" for key, value in values.items()) + " },")
            symbol = f"{prefix}_{plural}"
            declarations.append(f"static const tank_{name}_t {symbol}[] = {{\n" + "\n".join(rows) + "\n};")
            fields[plural] = symbol
        fields[name + "_count"] = len(records)

    return declarations, f"    {{\n{initializers(fields, 8)}\n    }},"


def tank_table(document):
    profiles = document["profiles"]
    default = document["active_profile"]
    if default not in profiles:
        raise ValueError(f"unknown default tank profile: {default!r}")
    declarations, rows = [], []
    for i, (key, profile) in enumerate(profiles.items()):
        data, row = tank_profile(i, key, profile)
        declarations.extend(data)
        rows.append(row)
    declarations.append("const tank_profile_t aquarium_tank_profiles[] = {\n" + "\n".join(rows) + "\n};")
    declarations.append("const size_t aquarium_tank_profile_count = "
                        "sizeof(aquarium_tank_profiles) / sizeof(aquarium_tank_profiles[0]);")
    declarations.append(f"const size_t aquarium_default_tank_profile = {list(profiles).index(default)};")
    return "\n\n".join(declarations)


def read_table(path, compile_data):
    try:
        return compile_data(json.loads(path.read_text(encoding="utf-8")))
    except (OSError, KeyError, TypeError, ValueError, AttributeError) as error:
        raise SystemExit(f"{path}: {error}") from None


def main():
    fish_path, roster_path, shape_path, tank_path, output_path = map(Path, sys.argv[1:])
    shapes = read_table(shape_path, lambda data: data)
    shape_data = read_table(shape_path, shape_table)
    catalog = read_table(fish_path, lambda data: data)
    indexes = read_table(fish_path, catalog_indexes)
    tables = [
        shape_data,
        read_table(fish_path, lambda data: fish_table(data, indexes, shapes)),
        read_table(roster_path, lambda data: roster_table(data, catalog, indexes)),
        read_table(tank_path, tank_table),
    ]
    output_path.write_text(
        '/* Generated from the aquarium JSON configuration files. */\n'
        '#include "fish_catalog.h"\n#include "tank_profile.h"\n\n'
        + "\n\n".join(tables) + "\n", encoding="utf-8"
    )


if __name__ == "__main__":
    main()
