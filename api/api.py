import json
import subprocess
from pathlib import Path

from fastapi import FastAPI, HTTPException, Query
from fastapi.middleware.cors import CORSMiddleware

# Get the Veridex project directory.
ROOT = Path(__file__).resolve().parent.parent

# Path to the compiled C++ search engine.
SEARCH_EXE = ROOT / "engine" / "search_api.exe"
AUTOCOMPLETE_EXE = ROOT / "engine" / "autocomplete_api.exe"

# Create the FastAPI application.
app = FastAPI(title="Veridex Search API")

# Allow the frontend to send requests to this API.
app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],
    allow_methods=["*"],
    allow_headers=["*"],
)


# Check whether the API is running.
@app.get("/")
def home():
    return {"message": "Veridex Search API is running"}


# Send search queries to the C++ engine and return its results.
@app.get("/search")
def search(
    q: str = Query(..., min_length=1),
    agency: str = "",
    limit: int = Query(20, ge=1, le=100)
):
    # Make sure the search executable exists.
    if not SEARCH_EXE.exists():
        raise HTTPException(500, "C++ search executable not found")

    try:
        # Run the C++ search engine with the user's query.
        process = subprocess.run(
            [str(SEARCH_EXE), q, agency, str(limit)],
            cwd=str(ROOT),
            capture_output=True,
            text=True,
            timeout=30
        )

        # Convert the C++ JSON response into a Python object.
        result = json.loads(process.stdout)

        # Handle errors reported by the C++ program.
        if process.returncode != 0:
            raise HTTPException(
                500, result.get("error", "Search failed")
            )

        return result

    # Handle searches that take longer than 30 seconds.
    except subprocess.TimeoutExpired:
        raise HTTPException(504, "Search timed out")

    # Handle invalid JSON returned by the C++ program.
    except json.JSONDecodeError:
        raise HTTPException(
            500, "Invalid response from C++ search engine"
        )

# Send autocomplete prefixes to the C++ Trie.
@app.get("/autocomplete")
def autocomplete(
    q: str = Query(..., min_length=1)
):
    # Make sure the C++ autocomplete executable exists.
    if not AUTOCOMPLETE_EXE.exists():
        raise HTTPException(
            500, "C++ autocomplete executable not found"
        )

    try:
        # Send the prefix to the C++ program.
        process = subprocess.run(
            [str(AUTOCOMPLETE_EXE), q],
            cwd=str(ROOT),
            capture_output=True,
            text=True,
            timeout=10
        )

        # Convert the JSON response into a Python object.
        result = json.loads(process.stdout)

        # Handle errors reported by C++.
        if process.returncode != 0:
            raise HTTPException(
                500, result.get("error", "Autocomplete failed")
            )

        return result

    except subprocess.TimeoutExpired:
        raise HTTPException(504, "Autocomplete timed out")

    except json.JSONDecodeError:
        raise HTTPException(
            500, "Invalid response from C++ autocomplete"
        )
