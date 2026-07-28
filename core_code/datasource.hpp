// datasource.hpp
//
// Umbrella header for the row-stream layer. Individual pieces live under
// datasource/ — split by backend so each stream (Postgres, MySQL, CSV) can
// be read/changed independently. Include this file (not the ones under
// datasource/) unless you specifically only need one piece.
#pragma once
#include "datasource/row.hpp"
#include "datasource/row_stream.hpp"
#include "datasource/postgres_row_stream.hpp"
#include "datasource/mysql_row_stream.hpp"
#include "datasource/csv_row_stream.hpp"
#include "datasource/make_row_stream.hpp"
