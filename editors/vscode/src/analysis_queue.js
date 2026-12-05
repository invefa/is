"use strict";

class AnalysisQueue {
    constructor() {
        this.pending = [];
        this.running = false;
    }

    run(signal, foreground, analyze) {
        if (signal.aborted) return Promise.resolve(null);
        return new Promise((resolve, reject) => {
            const task = { signal, foreground, analyze, resolve, reject };
            task.cancel = () => {
                this.pending.splice(this.pending.indexOf(task), 1);
                resolve(null);
            };
            signal.addEventListener("abort", task.cancel, { once: true });
            this.pending.push(task);
            void this.drain();
        });
    }

    async drain() {
        if (this.running) return;
        this.running = true;
        while (this.pending.length) {
            const foreground = this.pending.findIndex(task => task.foreground());
            const [task] = this.pending.splice(foreground < 0 ? 0 : foreground, 1);
            task.signal.removeEventListener("abort", task.cancel);
            try {
                task.resolve(await task.analyze());
            } catch (error) {
                task.reject(error);
            }
        }
        this.running = false;
    }
}

module.exports = { AnalysisQueue };
