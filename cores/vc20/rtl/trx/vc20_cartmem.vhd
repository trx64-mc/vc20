-- TRX VC-20 core (T350): the cartridge's memory in the DDR2, read and written through a small cache. Written for this project (TREX), no upstream code.
-- A byte is looked up by `addr` (24 bits: the window of the cartridge, flash and RAM, 16 MB at most) with `rd` high, in a direct mapped cache of 256 lines of 16 bytes
-- (one RAMB36 of data, one RAMB18 of tags); a miss fetches the line through the host's real-time DDR2 port c_* (ui_clk, one 128 bit read). `hold` is high while the
-- byte is not there: the caller takes the machine's clock enable away until it drops, so the CPU always sees a memory that answers in time. The machine's address is
-- stable from its CPU enable to the next one (28 sys_clk, 0.9 us), the DDR2's worst answer for this port is 0.7 us measured by the host (mig_arb: cart line max
-- 706 ns with the worst video load), so a miss costs a stall only when it is slower than the rest of the cycle; a hit costs nothing.
-- A write is the lookup of its byte (a miss fetches the line first: write allocate) and then, in the clock `wr` is high (the last clock of the CPU's cycle, as the
-- cartridge registers see it): the byte goes into the line and, posted, to the DDR2 as a write of one byte of a 128 bit word (mask bit 1 = byte not written, as the
-- host's mig_ui_model.v); with `wprog` the byte is old AND new (a flash program) and `prog_ok` says in the same clock whether the byte took the value.
-- `hold` also covers a posted write that has not left yet. A fill (one byte over lines of 16 bytes) runs in the background on ui_clk between the other requests of
-- the cache; `fill_busy` is high until the last line is accepted; the cache is not touched by it (the caller empties it with `inval` afterwards).
-- `inval` (one clock) empties the cache (256 clocks, the machine is held for them): the app changes the image only then, and the caller after a fill; `idle` is low from
-- `inval` until the cache is empty (the caller keeps the chip busy for it, so that no read after an erase finds a line from before it). `wbusy` is high while a posted write
-- has not reached the DDR2. The ui side takes a request or a fill by comparing the toggle with the last one it took (it is busy writing lines of a fill often enough that an
-- edge of the toggle alone would be missed, and the machine would be held for ever).
-- Timing of a hit: addr is registered with the BRAM address, the data and the tag come one clock later, `dout` and `hold` are valid two clocks after addr.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vc20_cartmem is
  generic (BASE : std_logic_vector(31 downto 0) := x"01000000");     -- DDR2 byte address of the window's start
  port (
    clk      : in  std_logic;                              -- sys_clk
    inval    : in  std_logic;
    rd       : in  std_logic;
    addr     : in  std_logic_vector(23 downto 0);
    dout     : out std_logic_vector(7 downto 0);
    hold     : out std_logic;
    idle     : out std_logic;                              -- low from `inval` until the cache is empty again (the sweep)
    wbusy    : out std_logic;                              -- a posted write has not reached the DDR2 yet
    wr       : in  std_logic;
    wdata    : in  std_logic_vector(7 downto 0);
    wprog    : in  std_logic;
    prog_ok  : out std_logic;
    fill_go  : in  std_logic;
    fill_line : in unsigned(19 downto 0);
    fill_cnt : in  unsigned(19 downto 0);
    fill_val : in  std_logic_vector(7 downto 0);
    fill_busy : out std_logic;
    st_miss  : out std_logic_vector(15 downto 0);          -- misses counted (bring-up)
    st_hold  : out std_logic_vector(15 downto 0);          -- clocks the machine was held, in units of 256 (bring-up)
    ui_clk   : in  std_logic;
    ui_rst   : in  std_logic;
    c_addr   : out std_logic_vector(26 downto 0);
    c_cmd    : out std_logic_vector(2 downto 0);
    c_en     : out std_logic;
    c_rdy    : in  std_logic;
    c_rd_data : in std_logic_vector(127 downto 0);
    c_rd_valid : in std_logic;
    c_wdf_data : out std_logic_vector(127 downto 0);
    c_wdf_mask : out std_logic_vector(15 downto 0);
    c_wdf_wren : out std_logic
  );
end entity;

architecture rtl of vc20_cartmem is
  type data_t is array (0 to 1023) of std_logic_vector(31 downto 0);
  type tag_t  is array (0 to 255)  of std_logic_vector(12 downto 0);
  signal data_m : data_t := (others => (others => '0'));
  signal tag_m  : tag_t  := (others => (others => '0'));
  attribute ram_style : string;
  attribute ram_style of data_m : signal is "block";
  attribute ram_style of tag_m  : signal is "block";

  signal idx, idx_q : unsigned(7 downto 0) := (others => '0');
  signal dq       : std_logic_vector(31 downto 0) := (others => '0');
  signal tq       : std_logic_vector(12 downto 0) := (others => '0');
  signal a_q      : std_logic_vector(23 downto 0) := (others => '0');
  signal rd_q     : std_logic := '0';
  signal hit, miss : std_logic;
  signal miss_q   : std_logic := '0';

  signal dwe, twe : std_logic := '0';
  signal daddr    : unsigned(9 downto 0) := (others => '0');
  signal dword    : std_logic_vector(31 downto 0) := (others => '0');
  signal taddr    : unsigned(7 downto 0) := (others => '0');
  signal tdata    : std_logic_vector(12 downto 0) := (others => '0');
  signal dout_i   : std_logic_vector(7 downto 0);

  type st_t is (S_IDLE, S_WAIT, S_FILL);
  signal st       : st_t := S_IDLE;
  signal fill_i   : unsigned(2 downto 0) := (others => '0');
  signal jl       : std_logic_vector(19 downto 0) := (others => '0');
  signal jidx     : unsigned(7 downto 0) := (others => '0');
  signal cool     : unsigned(2 downto 0) := (others => '0');
  signal sweep    : unsigned(8 downto 0) := "100000000";      -- 256 = idle
  signal inval_q  : std_logic := '0';
  signal rq_tgl   : std_logic := '0';
  signal dn_tgl   : std_logic := '0';
  signal dn_s     : std_logic_vector(2 downto 0) := "000";
  signal rq_s     : std_logic_vector(2 downto 0) := "000";
  signal ff_tgl, fd_tgl : std_logic := '0';
  signal rq_seen, ff_seen : std_logic := '0';                 -- the last request / fill toggle the ui side has taken (a toggle that comes while it is busy must not be missed)
  signal ff_s, fd_s : std_logic_vector(2 downto 0) := "000";
  signal ui_line  : std_logic_vector(127 downto 0) := (others => '0');
  signal miss_cnt : unsigned(15 downto 0) := (others => '0');
  signal hold_cnt : unsigned(23 downto 0) := (others => '0');
  attribute ASYNC_REG : string;
  attribute ASYNC_REG of dn_s, rq_s, ff_s, fd_s : signal is "TRUE";

  -- the posted write
  signal w_rq     : std_logic := '0';
  signal w_line   : std_logic_vector(19 downto 0) := (others => '0');
  signal w_lane   : unsigned(3 downto 0) := (others => '0');
  signal w_byte   : std_logic_vector(7 downto 0) := (others => '0');
  signal open_rq  : std_logic := '0';
  -- the request the ui side works on (stable while it is open)
  signal rq_wr    : std_logic := '0';
  signal rq_line  : std_logic_vector(19 downto 0) := (others => '0');
  signal rq_lane  : unsigned(3 downto 0) := (others => '0');
  signal rq_byte  : std_logic_vector(7 downto 0) := (others => '0');
  signal fs_line  : unsigned(19 downto 0) := (others => '0');
  signal fs_cnt   : unsigned(19 downto 0) := (others => '0');
  signal fs_val   : std_logic_vector(7 downto 0) := (others => '0');

  type u_t is (U_IDLE, U_ISSUE, U_WAITR, U_FISSUE);
  signal us       : u_t := U_IDLE;
  signal u_wr     : std_logic := '0';
  signal u_line   : std_logic_vector(19 downto 0) := (others => '0');
  signal u_lane   : unsigned(3 downto 0) := (others => '0');
  signal u_byte   : std_logic_vector(7 downto 0) := (others => '0');
  signal uf_act   : std_logic := '0';
  signal uf_line  : unsigned(19 downto 0) := (others => '0');
  signal uf_cnt   : unsigned(19 downto 0) := (others => '0');
  signal uf_val   : std_logic_vector(7 downto 0) := (others => '0');
  signal c_en_i   : std_logic := '0';
  signal c_wr_i   : std_logic := '0';
  signal c_addr_i : std_logic_vector(26 downto 0) := (others => '0');
  signal c_data_i : std_logic_vector(127 downto 0) := (others => '0');
  signal c_mask_i : std_logic_vector(15 downto 0) := (others => '1');
begin
  -- the hashed index: a fixed bank and a switched one do not share lines
  idx <= unsigned(addr(11 downto 4)) xor unsigned(addr(19 downto 12)) xor ("0000" & unsigned(addr(23 downto 20)));

  process (clk)
  begin
    if rising_edge(clk) then
      dq <= data_m(to_integer(idx & unsigned(addr(3 downto 2))));
      tq <= tag_m(to_integer(idx));
      if dwe = '1' then data_m(to_integer(daddr)) <= dword; end if;
      if twe = '1' then tag_m(to_integer(taddr)) <= tdata; end if;
      a_q   <= addr;
      idx_q <= idx;
      rd_q  <= rd;
    end if;
  end process;

  hit  <= '1' when tq(12) = '1' and tq(11 downto 0) = a_q(23 downto 12) else '0';
  miss <= rd_q and not hit;
  with a_q(1 downto 0) select dout_i <=
    dq(7 downto 0)   when "00",
    dq(15 downto 8)  when "01",
    dq(23 downto 16) when "10",
    dq(31 downto 24) when others;
  dout <= dout_i;
  prog_ok <= '1' when (dout_i and wdata) = wdata else '0';
  hold <= miss_q or w_rq or not sweep(8);
  fill_busy <= '1' when ff_tgl /= fd_s(2) else '0';
  idle  <= '1' when sweep(8) = '1' and inval = '0' and inval_q = '0' else '0';
  wbusy <= w_rq or open_rq;

  process (clk)
    variable i : integer;
    variable nb : std_logic_vector(7 downto 0);
    variable nw : std_logic_vector(31 downto 0);
  begin
    if rising_edge(clk) then
      miss_q <= miss or (inval_q and rd_q);
      dwe <= '0'; twe <= '0';
      dn_s <= dn_s(1 downto 0) & dn_tgl;
      fd_s <= fd_s(1 downto 0) & fd_tgl;
      inval_q <= inval;
      if inval = '1' and inval_q = '0' then sweep <= (others => '0'); end if;
      if cool /= 0 then cool <= cool - 1; end if;
      if hit = '0' and rd_q = '1' and miss_q = '1' then hold_cnt <= hold_cnt + 1; end if;
      if dn_s(2) /= dn_s(1) then open_rq <= '0'; end if;

      if fill_go = '1' then
        fs_line <= fill_line; fs_cnt <= fill_cnt; fs_val <= fill_val;
        ff_tgl <= not ff_tgl;
      end if;

      -- a write: the byte into the line (the lookup before it made the line present) and a posted write to the DDR2
      if wr = '1' and rd_q = '1' and hit = '1' and w_rq = '0' then
        if wprog = '1' then nb := dout_i and wdata; else nb := wdata; end if;
        nw := dq;
        case a_q(1 downto 0) is
          when "00" => nw(7 downto 0) := nb;
          when "01" => nw(15 downto 8) := nb;
          when "10" => nw(23 downto 16) := nb;
          when others => nw(31 downto 24) := nb;
        end case;
        dwe <= '1'; daddr <= idx_q & unsigned(a_q(3 downto 2)); dword <= nw;
        w_rq <= '1'; w_line <= a_q(23 downto 4); w_lane <= unsigned(a_q(3 downto 0)); w_byte <= nb;
      end if;

      case st is
        when S_IDLE =>
          if sweep(8) = '0' then
            twe <= '1'; taddr <= sweep(7 downto 0); tdata <= (others => '0');
            sweep <= sweep + 1;
          elsif w_rq = '1' and open_rq = '0' and dwe = '0' then
            rq_wr <= '1'; rq_line <= w_line; rq_lane <= w_lane; rq_byte <= w_byte;
            rq_tgl <= not rq_tgl; open_rq <= '1'; w_rq <= '0';
          elsif miss = '1' and cool = 0 and open_rq = '0' and w_rq = '0' then
            jl <= a_q(23 downto 4);
            jidx <= idx_q;
            rq_wr <= '0'; rq_line <= a_q(23 downto 4);
            rq_tgl <= not rq_tgl; open_rq <= '1';
            miss_cnt <= miss_cnt + 1;
            st <= S_WAIT;
          end if;
        when S_WAIT =>
          if dn_s(2) /= dn_s(1) then st <= S_FILL; fill_i <= (others => '0'); end if;
        when S_FILL =>
          fill_i <= fill_i + 1;
          if fill_i < 4 then
            dwe <= '1'; daddr <= jidx & fill_i(1 downto 0);
            i := to_integer(fill_i(1 downto 0));
            dword <= ui_line(32 * i + 31 downto 32 * i);
          else
            twe <= '1'; taddr <= jidx; tdata <= '1' & jl(19 downto 8);
            cool <= to_unsigned(5, 3);
            st <= S_IDLE;
          end if;
      end case;
    end if;
  end process;
  st_miss <= std_logic_vector(miss_cnt);
  st_hold <= std_logic_vector(hold_cnt(23 downto 8));

  -- ui_clk side: one request at a time (a 128 bit read, or the write of one byte), a fill of lines in between
  process (ui_clk)
    variable off : unsigned(31 downto 0);
  begin
    if rising_edge(ui_clk) then
      rq_s <= rq_s(1 downto 0) & rq_tgl;
      ff_s <= ff_s(1 downto 0) & ff_tgl;
      if ui_rst = '1' then
        us <= U_IDLE; c_en_i <= '0'; c_wr_i <= '0'; uf_act <= '0';
        fd_tgl <= ff_s(2); rq_seen <= rq_s(2); ff_seen <= ff_s(2);
      else
        case us is
          when U_IDLE =>
            if rq_s(2) /= rq_seen then
              rq_seen <= rq_s(2);
              u_wr <= rq_wr; u_line <= rq_line; u_lane <= rq_lane; u_byte <= rq_byte; us <= U_ISSUE;
            elsif ff_s(2) /= ff_seen then
              ff_seen <= ff_s(2);
              uf_line <= fs_line; uf_cnt <= fs_cnt; uf_val <= fs_val; uf_act <= '1';
              if fs_cnt = 0 then fd_tgl <= not fd_tgl; uf_act <= '0'; end if;
            elsif uf_act = '1' then
              us <= U_FISSUE;
            end if;
          when U_ISSUE =>
            c_en_i <= '1';
            off := unsigned(BASE) + resize(unsigned(u_line) & "0000", 32);
            c_addr_i <= std_logic_vector(off(27 downto 1));
            if u_wr = '1' then
              c_wr_i <= '1';
              for k in 0 to 15 loop c_data_i(8 * k + 7 downto 8 * k) <= u_byte; end loop;
              c_mask_i <= (others => '1'); c_mask_i(to_integer(u_lane)) <= '0';
            else
              c_wr_i <= '0';
            end if;
            if c_en_i = '1' and c_rdy = '1' then
              c_en_i <= '0'; c_wr_i <= '0';
              if u_wr = '1' then
                dn_tgl <= not dn_tgl; us <= U_IDLE;
              else
                us <= U_WAITR;
              end if;
            end if;
          when U_WAITR =>
            if c_rd_valid = '1' then
              ui_line <= c_rd_data; dn_tgl <= not dn_tgl; us <= U_IDLE;
            end if;
          when U_FISSUE =>
            c_en_i <= '1'; c_wr_i <= '1';
            off := unsigned(BASE) + resize(uf_line & "0000", 32);
            c_addr_i <= std_logic_vector(off(27 downto 1));
            for k in 0 to 15 loop c_data_i(8 * k + 7 downto 8 * k) <= uf_val; end loop;
            c_mask_i <= (others => '0');
            if c_en_i = '1' and c_rdy = '1' then
              c_en_i <= '0'; c_wr_i <= '0';
              uf_line <= uf_line + 1; uf_cnt <= uf_cnt - 1;
              if uf_cnt = 1 then uf_act <= '0'; fd_tgl <= not fd_tgl; end if;
              us <= U_IDLE;
            end if;
        end case;
      end if;
    end if;
  end process;
  c_en   <= c_en_i;
  c_addr <= c_addr_i;
  c_cmd  <= "000" when c_wr_i = '1' else "001";
  c_wdf_data <= c_data_i;
  c_wdf_mask <= c_mask_i;
  c_wdf_wren <= c_wr_i;
end architecture;
