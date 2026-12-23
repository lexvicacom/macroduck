-- Basic scalar macro
CREATE MACRO clamp(x, lo, hi) AS least(greatest(x, lo), hi);

-- Scalar macro with default parameter
CREATE MACRO pct_change(new_val, old_val, digits := 2) AS
    CASE
        WHEN old_val = 0 THEN NULL
        ELSE round(((new_val - old_val) * 100.0) / old_val, digits)
    END;

-- Typed parameter macro (tests DuckDB v2 UnboundType::TryDefaultBind)
CREATE MACRO safe_slug(s VARCHAR) AS
    trim(regexp_replace(lower(s), '[^a-z0-9]+', '-', 'g'), '-');

-- Comma-separated overload syntax (valid in both raw DuckDB SQL and native extension builds)
CREATE MACRO md_add(a) AS a + 1, (a, b) AS a + b, (a, b, c) AS a + b + c;

-- Macro referencing other macros defined in the same file
CREATE MACRO clamp_pct(new_val, old_val, lo, hi) AS
    clamp(pct_change(new_val, old_val), lo, hi);
