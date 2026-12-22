-- TRX VC-20 core (T350): the cartridge image in the DDR2, read through a small cache. Written for this project (TREX), no upstream code.
-- One byte per request: `addr` (an offset in the image, 21 bits = 2 MB) with `rd` high is looked up in a direct mapped cache of 256 lines of 16 bytes
-- (one RAMB36 of data, one RAMB18 of tags); a miss fetches the line through the host's real-time DDR2 port c_* (ui_clk, one 128 bit read at the byte
-- address BASE + line). `hold` is high while the byte is not there: the caller takes the machine's clock enable away until it drops, so the CPU always
-- sees a memory that answers in time. The machine's address is stable from its CPU enable to the next one (28 sys_clk, 0.9 us), the DDR2's worst
-- answer for this port is 0.7 us measured by the host (mig_arb: cart line max 706 ns with the worst video load), so a miss costs a stall only when it
-- is slower than the rest of the cycle; a hit costs nothing. `inval` (one clock, or while the machine is held) empties the cache: the app
-- changes the image only then.
-- Timing of a hit: addr is registered with the BRAM address, the data and the tag come one clock later, `dout` and `hold` are valid two clocks after addr.
-- The caller's clock enable must not tick for the machine's next bus cycle before these two clocks have passed; the machine changes its address at its CPU
-- enable and its next CPU enable is 28 clocks later, so it can not.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vc20_cartmem is
  generic (BASE : std_logic_vector(31 downto 0) := x"01000000");     -- DDR2 byte address of the image (the core window's start)
  port (
    clk      : in  std_logic;                              -- sys_clk
    inval    : in  std_logic;
    rd       : in  std_logic;
    addr     : in  std_logic_vector(20 downto 0);
    dout     : out std_logic_vector(7 downto 0);
    hold     : out std_logic;
    st_miss  : out std_logic_vector(15 downto 0);          -- misses counted (bring-up)
    st_hold  : out std_logic_vector(15 downto 0);          -- clocks the machine was held, in units of 256 (bring-up)
    ui_clk   : in  std_logic;
    ui_rst   : in  std_logic;
    c_addr   : out std_logic_vector(26 downto 0);
    c_cmd    : out std_logic_vector(2 downto 0);
    c_en     : out std_logic;
    c_rdy    : in  std_logic;
    c_rd_data : in std_logic_vector(127 downto 0);
    c_rd_valid : in std_logic
  );
end entity;

architecture rtl of vc20_cartmem is
  type data_t is array (0 to 1023) of std_logic_vector(31 downto 0);
  type tag_t  is array (0 to 255)  of std_logic_vector(9 downto 0);
  signal data_m : data_t := (others => (others => '0'));
  signal tag_m  : tag_t  := (others => (others => '0'));
  attribute ram_style : string;
  attribute ram_style of data_m : signal is "block";
  attribute ram_style of tag_m  : signal is "block";

  signal idx      : unsigned(7 downto 0);
  signal dq       : std_logic_vector(31 downto 0) := (others => '0');
  signal tq       : std_logic_vector(9 downto 0) := (others => '0');
  signal a_q      : std_logic_vector(20 downto 0) := (others => '0');
  signal rd_q     : std_logic := '0';
  signal hit, miss, miss_q : std_logic;

  signal dwe, twe : std_logic := '0';
  signal daddr    : unsigned(9 downto 0) := (others => '0');
  signal dword    : std_logic_vector(31 downto 0) := (others => '0');
  signal taddr    : unsigned(7 downto 0) := (others => '0');
  signal tdata    : std_logic_vector(9 downto 0) := (others => '0');

  type st_t is (S_IDLE, S_WAIT, S_FILL);
  signal st       : st_t := S_IDLE;
  signal fill_i   : unsigned(2 downto 0) := (others => '0');
  signal jl       : std_logic_vector(16 downto 0) := (others => '0');
  signal jidx     : unsigned(7 downto 0) := (others => '0');
  signal cool     : unsigned(2 downto 0) := (others => '0');
  signal sweep    : unsigned(8 downto 0) := "100000000";      -- 256 = idle
  signal inval_q  : std_logic := '0';
  signal rq_tgl   : std_logic := '0';
  signal dn_tgl   : std_logic := '0';
  signal dn_s     : std_logic_vector(2 downto 0) := "000";
  signal rq_s     : std_logic_vector(2 downto 0) := "000";
  signal ui_line  : std_logic_vector(127 downto 0) := (others => '0');
  signal miss_cnt : unsigned(15 downto 0) := (others => '0');
  signal hold_cnt : unsigned(23 downto 0) := (others => '0');
  attribute ASYNC_REG : string;
  attribute ASYNC_REG of dn_s, rq_s : signal is "TRUE";

  type u_t is (U_IDLE, U_ISSUE, U_WAITR);
  signal us       : u_t := U_IDLE;
  signal u_line   : std_logic_vector(16 downto 0) := (others => '0');
  signal c_en_i   : std_logic := '0';
  signal c_addr_i : std_logic_vector(26 downto 0) := (others => '0');
  signal rq_line  : std_logic_vector(16 downto 0) := (others => '0');   -- sys_clk side, stable while a request is open
begin
  -- the hashed index: a fixed bank and a switched one do not share lines
  idx <= unsigned(addr(11 downto 4)) xor unsigned(addr(19 downto 12));

  process (clk)
  begin
    if rising_edge(clk) then
      dq <= data_m(to_integer(idx & unsigned(addr(3 downto 2))));
      tq <= tag_m(to_integer(idx));
      if dwe = '1' then data_m(to_integer(daddr)) <= dword; end if;
      if twe = '1' then tag_m(to_integer(taddr)) <= tdata; end if;
      a_q  <= addr;
      rd_q <= rd;
    end if;
  end process;

  hit  <= '1' when tq(9) = '1' and tq(8 downto 0) = a_q(20 downto 12) else '0';
  miss <= rd_q and not hit;
  with a_q(1 downto 0) select dout <=
    dq(7 downto 0)   when "00",
    dq(15 downto 8)  when "01",
    dq(23 downto 16) when "10",
    dq(31 downto 24) when others;
  hold <= miss_q;

  process (clk)
    variable i : integer;
  begin
    if rising_edge(clk) then
      miss_q <= miss or (inval_q and rd_q);
      dwe <= '0'; twe <= '0';
      dn_s <= dn_s(1 downto 0) & dn_tgl;
      inval_q <= inval;
      if inval = '1' and inval_q = '0' then sweep <= (others => '0'); end if;
      if cool /= 0 then cool <= cool - 1; end if;
      if hit = '0' and rd_q = '1' and miss_q = '1' then hold_cnt <= hold_cnt + 1; end if;

      case st is
        when S_IDLE =>
          if sweep(8) = '0' then
            twe <= '1'; taddr <= sweep(7 downto 0); tdata <= (others => '0');
            sweep <= sweep + 1;
          elsif miss = '1' and cool = 0 then
            jl <= a_q(20 downto 4);
            jidx <= unsigned(a_q(11 downto 4)) xor unsigned(a_q(19 downto 12));
            rq_line <= a_q(20 downto 4);
            rq_tgl <= not rq_tgl;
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
            twe <= '1'; taddr <= jidx; tdata <= '1' & jl(16 downto 8);
            cool <= to_unsigned(5, 3);
            st <= S_IDLE;
          end if;
      end case;
    end if;
  end process;
  st_miss <= std_logic_vector(miss_cnt);
  st_hold <= std_logic_vector(hold_cnt(23 downto 8));

  -- ui_clk side: one 128 bit read per request
  process (ui_clk)
    variable off : unsigned(31 downto 0);
  begin
    if rising_edge(ui_clk) then
      rq_s <= rq_s(1 downto 0) & rq_tgl;
      if ui_rst = '1' then
        us <= U_IDLE; c_en_i <= '0';
      else
        case us is
          when U_IDLE =>
            if rq_s(2) /= rq_s(1) then
              u_line <= rq_line; us <= U_ISSUE;
            end if;
          when U_ISSUE =>
            c_en_i <= '1';
            off := unsigned(BASE) + resize(unsigned(u_line) & "0000", 32);
            c_addr_i <= std_logic_vector(off(27 downto 1));
            if c_en_i = '1' and c_rdy = '1' then
              c_en_i <= '0'; us <= U_WAITR;
            end if;
          when U_WAITR =>
            if c_rd_valid = '1' then
              ui_line <= c_rd_data; dn_tgl <= not dn_tgl; us <= U_IDLE;
            end if;
        end case;
      end if;
    end if;
  end process;
  c_en   <= c_en_i;
  c_addr <= c_addr_i;
  c_cmd  <= "001";
end architecture;
