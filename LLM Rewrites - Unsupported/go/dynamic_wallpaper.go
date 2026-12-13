package main

import (
	"encoding/json"
	"fmt"
	"log"
	"net/http"
	"os/exec"
	"path/filepath"
	"strings"
	"time"

	_ "time/tzdata"
)

const (
	apiURL   = "https://api.sunrisesunset.io/json?lat=37.3346&lng=-122.0090&timezone=America%2FLos_Angeles"
	timezone = "America/Los_Angeles"
)

var wallpapers = map[string]string{
	"dawn":  "/home/v/Pictures/Wallpapers/_Tahoe/26-Tahoe-Beach-Dawn.png",
	"day":   "/home/v/Pictures/Wallpapers/_Tahoe/26-Tahoe-Beach-Day.png",
	"dusk":  "/home/v/Pictures/Wallpapers/_Tahoe/26-Tahoe-Beach-Dusk.png",
	"night": "/home/v/Pictures/Wallpapers/_Tahoe/26-Tahoe-Beach-Night.png",
}

type apiResponse struct {
	Status  string `json:"status"`
	Results struct {
		FirstLight string `json:"first_light"`
		Sunrise    string `json:"sunrise"`
		GoldenHour string `json:"golden_hour"`
		Sunset     string `json:"sunset"`
	} `json:"results"`
}

type display struct {
	id, image string
}

type period struct {
	name       string
	start, end int
}

func main() {
	if err := run(); err != nil {
		log.Fatalf("dynamic wallpaper: %v", err)
	}
}

func run() error {
	solar, err := fetchSolarTimes()
	if err != nil {
		return err
	}

	periods := []period{
		{"dawn", solar["first_light"], solar["sunrise"]},
		{"day", solar["sunrise"], solar["golden_hour"]},
		{"dusk", solar["golden_hour"], solar["sunset"]},
		{"night", solar["sunset"], solar["first_light"]},
	}

	loc, err := time.LoadLocation(timezone)
	if err != nil {
		return err
	}
	now := time.Now().In(loc)
	seconds := now.Hour()*3600 + now.Minute()*60 + now.Second()
	current := periodAt(periods, seconds)
	expected := wallpapers[current]
	if expected == "" {
		return fmt.Errorf("no wallpaper configured for %s", current)
	}

	displays, err := getDisplays()
	if err != nil {
		return err
	}

	changed := false
	for _, d := range displays {
		if d.image == expected {
			fmt.Printf("%s matches %s for monitor %s\n", filepath.Base(expected), current, d.id)
			continue
		}
		fmt.Printf("Changing wallpaper to %s from %s on %s\n",
			filepath.Base(expected), filepath.Base(d.image), d.id)
		changed = true
	}
	if changed {
		output, err := exec.Command("awww", "img", expected).CombinedOutput()
		if err != nil {
			return fmt.Errorf("set wallpaper: %w: %s", err, strings.TrimSpace(string(output)))
		}
	}
	return nil
}

func fetchSolarTimes() (map[string]int, error) {
	client := http.Client{Timeout: 10 * time.Second}
	resp, err := client.Get(apiURL)
	if err != nil {
		return nil, fmt.Errorf("fetch solar times: %w", err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("solar API returned %s", resp.Status)
	}

	var data apiResponse
	if err := json.NewDecoder(resp.Body).Decode(&data); err != nil {
		return nil, fmt.Errorf("decode solar response: %w", err)
	}
	if data.Status != "" && data.Status != "OK" {
		return nil, fmt.Errorf("solar API status: %s", data.Status)
	}

	values := []struct{ name, value string }{
		{"first_light", data.Results.FirstLight},
		{"sunrise", data.Results.Sunrise},
		{"golden_hour", data.Results.GoldenHour},
		{"sunset", data.Results.Sunset},
	}
	times := make(map[string]int, len(values))
	for _, v := range values {
		parsed, err := parseSolarTime(v.value)
		if err != nil {
			return nil, fmt.Errorf("parse %s: %w", v.name, err)
		}
		times[v.name] = parsed
	}
	return times, nil
}

func parseSolarTime(value string) (int, error) {
	for _, layout := range []string{"3:04:05 PM", "3:04 PM"} {
		t, err := time.Parse(layout, strings.TrimSpace(value))
		if err == nil {
			return t.Hour()*3600 + t.Minute()*60 + t.Second(), nil
		}
	}
	return 0, fmt.Errorf("unsupported time %q", value)
}

func periodAt(periods []period, now int) string {
	for _, p := range periods {
		if (p.start <= p.end && p.start <= now && now < p.end) ||
			(p.start > p.end && (now >= p.start || now < p.end)) {
			return p.name
		}
	}
	return "night"
}

func getDisplays() ([]display, error) {
	output, err := exec.Command("awww", "query").Output()
	if err != nil {
		return nil, fmt.Errorf("awww query: %w", err)
	}

	var displays []display
	for _, line := range strings.Split(string(output), "\n") {
		fields := strings.Fields(line)
		if len(fields) >= 3 {
			displays = append(displays, display{
				id:    strings.TrimSuffix(fields[1], ":"),
				image: strings.Trim(fields[len(fields)-1], `"'`),
			})
		}
	}
	if len(displays) == 0 {
		return nil, fmt.Errorf("awww query returned no displays")
	}
	return displays, nil
}
