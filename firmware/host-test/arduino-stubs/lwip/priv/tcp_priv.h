#pragma once
struct tcp_pcb;
extern struct tcp_pcb* tcp_tw_pcbs;
void tcp_abort(struct tcp_pcb* pcb);
