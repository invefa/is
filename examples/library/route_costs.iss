enum Road { local, highway, blocked }
let costs: i32[Road] = [local => 2, highway => 5, blocked => 0];

const Multiplier = {
    use step = 0;
    use factor = 1;
    const while step < 3 {
        use factor := const (factor * 2);
        use step := const (step + 1);
    };
    done factor;
};

fn score(cost: i32, passengers: i32): i32 {
    match passengers {
        0 => 0,
        1..=4 => cost * passengers,
        _ => cost * 4 + _(cost, passengers - 4),
    }
}

struct Trip { road: Road, passengers: i32 }
let trips = [Trip{Road::local(), 3}, Trip{Road::highway(), 6}, Trip{Road::blocked(), 2}];
let mut result = [0, 0, 0];
let before = result;
let mut i: usize = 0;
while i < trips.len {
    let trip = trips[i];
    result[i] = score(costs[trip.road], trip.passengers) * Multiplier;
    i += 1usize;
};
assert(before[1] == 0);
assert(result[0] + result[1] + result[2] == 288);
