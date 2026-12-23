-- Dynamic table macros using query_table() and COLUMNS()
CREATE MACRO top_n(tbl, col, n := 5) AS TABLE
    SELECT *
    FROM query_table(tbl)
    ORDER BY COLUMNS(lambda c: c = col) DESC
    LIMIT n;

CREATE MACRO summary_stats(tbl, col) AS TABLE
    SELECT
        count(*) AS n,
        min(COLUMNS(lambda c: c = col)) AS min_val,
        max(COLUMNS(lambda c: c = col)) AS max_val
    FROM query_table(tbl);
