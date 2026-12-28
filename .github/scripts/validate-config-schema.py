#!/usr/bin/env python3
"""Validate schemas/rightstamp.schema.json and verify TOML config files against it."""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import sys
import tomllib
from typing import Any

EXPECTED_ROOT_KEYS = {
    "min_version",
    "preamble_blank_lines",
    "header_blank_lines",
    "excludes",
    "git",
    "props",
    "comment_styles",
    "license",
    "style",
}


def resolve_ref(root_schema: dict[str, Any], ref: str) -> dict[str, Any]:
    if not ref.startswith("#/"):
        raise ValueError(f"Unsupported external $ref '{ref}'")
    node: Any = root_schema
    for part in ref[2:].split("/"):
        node = node[part]
    if not isinstance(node, dict):
        raise ValueError(f"$ref '{ref}' did not resolve to a schema object")
    return node


def check_type(instance: Any, expected_type: str) -> bool:
    if expected_type == "object":
        return isinstance(instance, dict)
    if expected_type == "array":
        return isinstance(instance, list)
    if expected_type == "string":
        return isinstance(instance, str)
    if expected_type == "boolean":
        return isinstance(instance, bool)
    if expected_type == "integer":
        return isinstance(instance, int) and not isinstance(instance, bool)
    if expected_type == "number":
        return isinstance(instance, (int, float)) and not isinstance(instance, bool)
    raise ValueError(f"Unsupported JSON Schema type '{expected_type}'")


def validate_node(
        instance: Any,
        schema: dict[str, Any],
        root_schema: dict[str, Any],
        path: str = "$",
) -> list[str]:
    if "$ref" in schema:
        target = resolve_ref(root_schema, schema["$ref"])
        merged = {**target, **{k: v for k, v in schema.items() if k != "$ref"}}
        return validate_node(instance, merged, root_schema, path)

    errors: list[str] = []

    if "type" in schema and not check_type(instance, schema["type"]):
        return [f"{path}: expected type '{schema['type']}', got '{type(instance).__name__}'"]

    if "enum" in schema and instance not in schema["enum"]:
        errors.append(f"{path}: '{instance}' is not one of {schema['enum']}")

    if isinstance(instance, (int, float)) and not isinstance(instance, bool):
        if "minimum" in schema and instance < schema["minimum"]:
            errors.append(f"{path}: value {instance} is less than minimum {schema['minimum']}")
        if "maximum" in schema and instance > schema["maximum"]:
            errors.append(f"{path}: value {instance} is greater than maximum {schema['maximum']}")

    if isinstance(instance, str):
        if "minLength" in schema and len(instance) < schema["minLength"]:
            errors.append(f"{path}: string shorter than minLength {schema['minLength']}")
        if "pattern" in schema and not re.search(schema["pattern"], instance):
            errors.append(f"{path}: '{instance}' does not match pattern '{schema['pattern']}'")

    if isinstance(instance, list):
        if "minItems" in schema and len(instance) < schema["minItems"]:
            errors.append(f"{path}: array has {len(instance)} item(s), minItems is {schema['minItems']}")
        if "items" in schema:
            for idx, elem in enumerate(instance):
                errors.extend(validate_node(elem, schema["items"], root_schema, f"{path}[{idx}]"))

    if isinstance(instance, dict):
        for req_key in schema.get("required", []):
            if req_key not in instance:
                errors.append(f"{path}: missing required key '{req_key}'")

        props = schema.get("properties", {})
        addl = schema.get("additionalProperties", True)
        prop_names_schema = schema.get("propertyNames")

        for key, val in instance.items():
            key_path = f"{path}.{key}"
            if prop_names_schema is not None:
                errors.extend(validate_node(key, prop_names_schema, root_schema, f"{key_path}<name>"))
            if key in props:
                errors.extend(validate_node(val, props[key], root_schema, key_path))
            elif addl is False:
                errors.append(f"{path}: unknown property '{key}'")
            elif isinstance(addl, dict):
                errors.extend(validate_node(val, addl, root_schema, key_path))

    if "not" in schema and not validate_node(instance, schema["not"], root_schema, path):
        errors.append(f"{path}: matched forbidden 'not' schema")

    if "anyOf" in schema:
        if not any(not validate_node(instance, sub, root_schema, path) for sub in schema["anyOf"]):
            errors.append(f"{path}: did not satisfy any branch of 'anyOf'")

    if "oneOf" in schema:
        matches = sum(1 for sub in schema["oneOf"] if not validate_node(instance, sub, root_schema, path))
        if matches != 1:
            errors.append(f"{path}: matched {matches} branches of 'oneOf' (expected exactly 1)")

    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--schema",
        default="schemas/rightstamp.schema.json",
        help="Path to rightstamp.schema.json",
    )
    parser.add_argument(
        "configs",
        nargs="*",
        default=["rightstamp.toml"],
        help="TOML configuration file(s) to validate against the schema",
    )
    args = parser.parse_args(argv)

    schema_path = pathlib.Path(args.schema)
    schema = json.loads(schema_path.read_text(encoding="utf-8"))

    if schema.get("$schema") != "http://json-schema.org/draft-07/schema#":
        print(f"error: {schema_path} must declare JSON Schema draft-07", file=sys.stderr)
        return 1

    actual_root_keys = set(schema.get("properties", {}).keys())
    if actual_root_keys != EXPECTED_ROOT_KEYS:
        print(
            f"error: {schema_path} root properties {sorted(actual_root_keys)} "
            f"do not match expected {sorted(EXPECTED_ROOT_KEYS)}",
            file=sys.stderr,
        )
        return 1

    status = 0
    for cfg_file in args.configs:
        cfg_path = pathlib.Path(cfg_file)
        data = tomllib.loads(cfg_path.read_text(encoding="utf-8"))
        violations = validate_node(data, schema, schema)
        if violations:
            print(f"error: {cfg_path} failed schema validation:", file=sys.stderr)
            for violation in violations:
                print(f"  - {violation}", file=sys.stderr)
            status = 1
        else:
            print(f"Validated {cfg_path} against {schema_path}.")

    return status


if __name__ == "__main__":
    raise SystemExit(main())
